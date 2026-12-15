using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Pipes;
using System.Reflection;
using System.Security.AccessControl;
using System.Security.Principal;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;
using Microsoft.Win32;

[assembly: AssemblyTitle("KiduPuTTY MCP")]
[assembly: AssemblyProduct("KiduPuTTY suite")]
[assembly: AssemblyVersion("1.0.0.0")]

internal static class KiduMcp
{
    const string Root = @"Software\KiduPuTTY\KiduPuTTY";
    const string Settings = Root + @"\MCP";
    const string Run = @"Software\Microsoft\Windows\CurrentVersion\Run";
    const string RunName = "KiduPuTTY MCP";
    const int MaxLine = 1024 * 1024;
    static readonly Encoding Utf8 = new UTF8Encoding(false, true);
    static readonly SecurityIdentifier User = WindowsIdentity.GetCurrent().User;
    static readonly string Name = "KiduPuTTY.MCP." + User.Value + "." + Process.GetCurrentProcess().SessionId;
    static readonly string Exe = Assembly.GetExecutingAssembly().Location;

    enum Mode { Disabled, Manual, OnDemand, SignIn }

    static Mode Startup()
    {
        object value = Registry.GetValue(@"HKEY_CURRENT_USER\" + Settings, "StartupMode", 0);
        return value is int && Enum.IsDefined(typeof(Mode), value) ? (Mode)(int)value : Mode.Disabled;
    }

    static int Main(string[] args)
    {
        try {
            string command = args.Length == 0 ? "--stdio" : args[0];
            switch (command) {
              case "--stdio": return Bridge();
              case "--daemon": Serve(false); break;
              case "--autostart": Serve(true); break;
              case "--status": return Running() ? 0 : 1;
              case "--start": Start(); break;
              case "--stop": Stop(); break;
              case "--configure":
                int mode;
                if (args.Length != 2 || !int.TryParse(args[1], out mode) ||
                    !Enum.IsDefined(typeof(Mode), mode)) return 2;
                Configure((Mode)mode);
                break;
              default: return 2;
            }
            return 0;
        } catch (Exception e) {
            Console.Error.WriteLine("KiduPuTTY MCP: " + e.Message);
            return 2;
        }
    }

    static void Configure(Mode mode)
    {
        using (var gate = new Mutex(false, Name + ".config")) {
            try { gate.WaitOne(); } catch (AbandonedMutexException) { }
            try {
                using (var run = Registry.CurrentUser.CreateSubKey(Run))
                using (var settings = Registry.CurrentUser.CreateSubKey(Settings)) {
                    object old = run.GetValue(RunName);
                    try {
                        if (mode == Mode.SignIn) run.SetValue(RunName, "\"" + Exe + "\" --autostart");
                        else run.DeleteValue(RunName, false);
                        settings.SetValue("StartupMode", (int)mode, RegistryValueKind.DWord);
                    } catch {
                        if (old == null) run.DeleteValue(RunName, false);
                        else run.SetValue(RunName, old);
                        throw;
                    }
                }
                if (mode == Mode.Disabled) Stop();
                if (mode == Mode.SignIn) Start();
            } finally { gate.ReleaseMutex(); }
        }
    }

    static bool Running()
    {
        EventWaitHandle stop;
        if (!EventWaitHandle.TryOpenExisting(Name + ".stop", out stop)) return false;
        using (stop) return !stop.WaitOne(0);
    }

    static void Start()
    {
        if (Startup() == Mode.Disabled) throw new IOException("Enable a startup mode first.");
        if (Running()) return;
        using (var child = Process.Start(new ProcessStartInfo(Exe, "--daemon") {
            UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardInput = true, RedirectStandardOutput = true, RedirectStandardError = true
        })) {
            for (int i = 0; i < 100; i++) {
                if (Running()) return;
                Thread.Sleep(30);
            }
        }
        throw new IOException("The background server did not start.");
    }

    static void Stop()
    {
        EventWaitHandle stop;
        if (!EventWaitHandle.TryOpenExisting(Name + ".stop", out stop)) return;
        using (stop) stop.Set();
        using (var owner = new Mutex(false, Name + ".owner")) {
            try {
                if (!owner.WaitOne(3000)) throw new IOException("Timed out stopping the server.");
            } catch (AbandonedMutexException) { }
            owner.ReleaseMutex();
        }
    }

    static NamedPipeServerStream Listener()
    {
        var acl = new PipeSecurity();
        acl.AddAccessRule(new PipeAccessRule(new SecurityIdentifier(WellKnownSidType.NetworkSid, null),
            PipeAccessRights.FullControl, AccessControlType.Deny));
        acl.AddAccessRule(new PipeAccessRule(User, PipeAccessRights.FullControl, AccessControlType.Allow));
        return new NamedPipeServerStream(Name, PipeDirection.InOut, NamedPipeServerStream.MaxAllowedServerInstances,
            PipeTransmissionMode.Byte, PipeOptions.Asynchronous, 4096, 4096, acl);
    }

    static void Serve(bool signIn)
    {
        using (var owner = new Mutex(false, Name + ".owner")) {
            try { if (!owner.WaitOne(0)) return; } catch (AbandonedMutexException) { }
            try {
                Mode mode = Startup();
                if (mode == Mode.Disabled || (signIn && mode != Mode.SignIn)) return;
                using (var stop = new EventWaitHandle(false, EventResetMode.ManualReset, Name + ".stop")) {
                    while (!stop.WaitOne(0) && Startup() != Mode.Disabled) {
                        var pipe = Listener();
                        try {
                            var pending = pipe.BeginWaitForConnection(null, null);
                            var handles = new WaitHandle[] {stop, pending.AsyncWaitHandle};
                            int ready;
                            do {
                                ready = WaitHandle.WaitAny(handles, 30000);
                                // A cleanup or disable in another logon session also applies here.
                                if (ready == 0 || Startup() == Mode.Disabled) return;
                            } while (ready == WaitHandle.WaitTimeout);
                            pipe.EndWaitForConnection(pending);
                            pending.AsyncWaitHandle.Close();
                            ThreadPool.QueueUserWorkItem(HandleClient, pipe);
                            pipe = null;
                        } finally { if (pipe != null) pipe.Dispose(); }
                    }
                }
            } finally { owner.ReleaseMutex(); }
        }
    }

    static void HandleClient(object state)
    {
        using (var pipe = (NamedPipeServerStream)state) {
            try {
                using (var reader = new StreamReader(pipe, Utf8))
                using (var writer = new StreamWriter(pipe, Utf8) { AutoFlush = true, NewLine = "\n" }) {
                    string line;
                    while ((line = ReadLine(reader)) != null && Startup() != Mode.Disabled) {
                        string response;
                        try { response = Dispatch(line); }
                        catch (Exception) {
                            // Keep failures scoped to this client and avoid exposing registry data.
                            return;
                        }
                        writer.WriteLine(response ?? "");
                    }
                }
            } catch (IOException) { } catch (InvalidDataException) { } catch (ArgumentException) { }
        }
    }

    static string ReadLine(TextReader reader)
    {
        var line = new StringBuilder();
        int ch;
        while ((ch = reader.Read()) >= 0 && ch != '\n') {
            if (line.Length >= MaxLine) throw new InvalidDataException("MCP message too large.");
            line.Append((char)ch);
        }
        return ch < 0 && line.Length == 0 ? null : line.ToString();
    }

    static string Forward(string request)
    {
        Mode mode = Startup();
        if (mode == Mode.Disabled) throw new IOException("MCP is disabled in KiduPuTTY settings.");
        if (mode != Mode.Manual) Start();
        using (var pipe = new NamedPipeClientStream(".", Name, PipeDirection.InOut, PipeOptions.None,
                                                    TokenImpersonationLevel.Identification)) {
            pipe.Connect(3000);
            using (var reader = new StreamReader(pipe, Utf8))
            using (var writer = new StreamWriter(pipe, Utf8) { AutoFlush = true, NewLine = "\n" }) {
                writer.WriteLine(request);
                string response = reader.ReadLine();
                if (response == null) throw new IOException("The background server stopped.");
                return response;
            }
        }
    }

    static string Unavailable(string request)
    {
        var json = new JavaScriptSerializer { MaxJsonLength = MaxLine };
        object parsed;
        try { parsed = json.DeserializeObject(request); }
        catch (ArgumentException) { return json.Serialize(Error(null, -32700, "Parse error")); }
        catch (InvalidOperationException) { return json.Serialize(Error(null, -32700, "Parse error")); }
        var fields = parsed as Dictionary<string, object>;
        if (Field(fields, "jsonrpc") as string != "2.0" || !(Field(fields, "method") is string))
            return json.Serialize(Error(Field(fields, "id"), -32600, "Invalid request"));
        if (!fields.ContainsKey("id")) return "";
        return json.Serialize(Error(fields["id"], -32000,
            "KiduPuTTY MCP is unavailable. Check Session > MCP Server and retry."));
    }

    static int Bridge()
    {
        using (var input = new StreamReader(Console.OpenStandardInput(), Utf8))
        using (var output = new StreamWriter(Console.OpenStandardOutput(), Utf8) { AutoFlush = true, NewLine = "\n" }) {
            string request;
            while ((request = ReadLine(input)) != null) {
                // The daemon is stateless. Connect per message so replacing it
                // between requests never invalidates the agent's stdio session.
                string response;
                try { response = Forward(request); }
                catch (IOException) { response = Unavailable(request); }
                catch (TimeoutException) { response = Unavailable(request); }
                if (response.Length != 0) output.WriteLine(response);
            }
        }
        return 0;
    }

    static object Error(object id, int code, string message)
    {
        return new { jsonrpc = "2.0", id, error = new { code, message } };
    }

    static object Field(Dictionary<string, object> fields, string key)
    {
        object value;
        return fields != null && fields.TryGetValue(key, out value) ? value : null;
    }

    static object ListSessions(JavaScriptSerializer json)
    {
        using (var sessions = Registry.CurrentUser.OpenSubKey(Root + @"\Sessions")) {
            var names = new List<string>();
            if (sessions != null) foreach (string key in sessions.GetSubKeyNames()) {
                // Registry keys use percent-escaped bytes in PuTTY's Windows code page.
                var bytes = new List<byte>();
                for (int i = 0; i < key.Length; i++) {
                    byte b;
                    if (key[i] == '%' && i + 2 < key.Length && byte.TryParse(key.Substring(i+1,2),
                        System.Globalization.NumberStyles.HexNumber, null, out b)) {
                        bytes.Add(b); i += 2;
                    } else bytes.AddRange(Encoding.Default.GetBytes(key[i].ToString()));
                }
                names.Add(Encoding.Default.GetString(bytes.ToArray()));
            }
            names.Sort(StringComparer.OrdinalIgnoreCase);
            return new { content = new[] { new { type = "text", text = json.Serialize(names) } } };
        }
    }

    static string Dispatch(string line)
    {
        var json = new JavaScriptSerializer { MaxJsonLength = MaxLine };
        object parsed;
        try { parsed = json.DeserializeObject(line); }
        catch (Exception) { return json.Serialize(Error(null, -32700, "Parse error")); }
        var req = parsed as Dictionary<string, object>;
        object id = Field(req, "id");
        string method = Field(req, "method") as string;
        if (Field(req, "jsonrpc") as string != "2.0" || method == null)
            return json.Serialize(Error(id, -32600, "Invalid request"));
        if (!req.ContainsKey("id")) return null;
        var param = Field(req, "params") as Dictionary<string, object>;
        object result;
        switch (method) {
          case "initialize":
            string version = Field(param, "protocolVersion") as string;
            if (version != "2024-11-05" && version != "2025-03-26" && version != "2025-06-18")
                version = "2025-11-25";
            result = new { protocolVersion = version, capabilities = new { tools = new Dictionary<string,object>() },
                           serverInfo = new { name = "kiduputty",
                               version = typeof(KiduMcp).Assembly.GetName().Version.ToString(3) } };
            break;
          case "ping": result = new Dictionary<string,object>(); break;
          case "tools/list":
            result = new { tools = new[] { new { name = "list_sessions", description = "List saved KiduPuTTY session names.",
                inputSchema = new { type = "object", properties = new Dictionary<string,object>(), additionalProperties = false } } } };
            break;
          case "tools/call":
            var arguments = Field(param, "arguments") as Dictionary<string, object>;
            if (Field(param, "name") as string != "list_sessions" ||
                (param.ContainsKey("arguments") && (arguments == null || arguments.Count != 0)))
                return json.Serialize(Error(id, -32602, "Unknown tool or invalid arguments"));
            try { result = ListSessions(json); }
            catch (UnauthorizedAccessException) {
                return json.Serialize(Error(id, -32603, "Cannot read saved sessions."));
            } catch (System.Security.SecurityException) {
                return json.Serialize(Error(id, -32603, "Cannot read saved sessions."));
            } catch (IOException) {
                return json.Serialize(Error(id, -32603, "Cannot read saved sessions."));
            }
            break;
          default: return json.Serialize(Error(id, -32601, "Method not found"));
        }
        return json.Serialize(new { jsonrpc = "2.0", id, result });
    }
}
