using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.IO.Pipes;
using System.Management.Automation;
using System.Management.Automation.Host;
using System.Management.Automation.Runspaces;
using System.Text;

public sealed class GshPowerShellHost : PSHost
{
    private readonly PSHost original;
    private readonly Guid id = Guid.NewGuid();
    private bool exitRequested;
    private int exitCode;
    private readonly object gate = new object();
    private PowerShell active;

    private GshPowerShellHost(PSHost originalHost)
    {
        original = originalHost;
    }

    public override Guid InstanceId { get { return id; } }
    public override string Name { get { return "GSH"; } }
    public override Version Version { get { return original.Version; } }
    public override PSHostUserInterface UI { get { return original.UI; } }
    public override CultureInfo CurrentCulture { get { return original.CurrentCulture; } }
    public override CultureInfo CurrentUICulture { get { return original.CurrentUICulture; } }
    public override void SetShouldExit(int code) { exitRequested = true; exitCode = code; }
    public override void EnterNestedPrompt() { original.EnterNestedPrompt(); }
    public override void ExitNestedPrompt() { original.ExitNestedPrompt(); }
    public override void NotifyBeginApplication() { original.NotifyBeginApplication(); }
    public override void NotifyEndApplication() { original.NotifyEndApplication(); }

    private void Cancel(object sender, ConsoleCancelEventArgs args)
    {
        args.Cancel = true;
        lock (gate)
        {
            if (active != null) active.Stop();
        }
    }

    private int Execute(Runspace runspace, string command)
    {
        IList beforeErrors = runspace.SessionStateProxy.GetVariable("Error") as IList;
        object previousError = beforeErrors != null && beforeErrors.Count > 0 ? beforeErrors[0] : null;
        using (PowerShell pipeline = PowerShell.Create())
        {
            pipeline.Runspace = runspace;
            runspace.SessionStateProxy.SetVariable("__gshSuccess", true);
            // Do not parse/requote the user's PowerShell language in the C front end.
            pipeline.AddScript(command + "\n$global:__gshSuccess = $?;", false);
            pipeline.Commands.Commands[0].MergeMyResults(PipelineResultTypes.Error, PipelineResultTypes.Output);
            pipeline.AddCommand("Out-Default");
            lock (gate) { active = pipeline; }
            try
            {
                pipeline.Invoke();
                if (exitRequested) return exitCode;
                object success = runspace.SessionStateProxy.GetVariable("__gshSuccess");
                if (success is bool && !(bool)success)
                {
                    IList errors = runspace.SessionStateProxy.GetVariable("Error") as IList;
                    ErrorRecord latest = errors != null && errors.Count > 0 ? errors[0] as ErrorRecord : null;
                    if (latest != null && !Object.ReferenceEquals(latest, previousError) &&
                        !latest.FullyQualifiedErrorId.StartsWith("NativeCommandError", StringComparison.Ordinal))
                        return 1;
                    object code = runspace.SessionStateProxy.GetVariable("LASTEXITCODE");
                    return code is int && (int)code != 0 ? (int)code : 1;
                }
                return 0;
            }
            catch (PipelineStoppedException)
            {
                UI.WriteErrorLine("Command canceled.");
                return 130;
            }
            catch (RuntimeException error)
            {
                UI.WriteErrorLine(error.ErrorRecord.ToString());
                return 1;
            }
            finally
            {
                lock (gate) { active = null; }
            }
        }
    }

    private static void Reply(BinaryWriter writer, Runspace runspace, int status, bool exiting)
    {
        string directory = runspace.SessionStateProxy.Path.CurrentFileSystemLocation.ProviderPath;
        byte[] path = Encoding.UTF8.GetBytes(directory);
        writer.Write(status);
        writer.Write(exiting ? 1 : 0);
        writer.Write(path.Length);
        writer.Write(path);
        writer.Flush();
    }

    private static void Complete(BinaryWriter writer, Runspace runspace, byte[] request)
    {
        int status = 0;
        byte[] response;
        try
        {
            if (request.Length < 4) throw new InvalidDataException("Missing completion cursor");
            int cursor = BitConverter.ToInt32(request, 0);
            string input = Encoding.UTF8.GetString(request, 4, request.Length - 4);
            if (cursor < 0 || cursor > input.Length) throw new InvalidDataException("Invalid completion cursor");
            using (PowerShell pipeline = PowerShell.Create())
            {
                pipeline.Runspace = runspace;
                CommandCompletion completion = CommandCompletion.CompleteInput(input, cursor, null, pipeline);
                if (completion.CompletionMatches.Count > 2048)
                    throw new InvalidOperationException("More than 2048 matches; type a narrower prefix");
                List<string> fields = new List<string>();
                int index = completion.ReplacementIndex;
                int length = completion.ReplacementLength;
                if (index < 0) { index = cursor; length = 0; }
                fields.Add(input.Substring(0, index));
                fields.Add(input.Substring(index + length));
                foreach (CompletionResult match in completion.CompletionMatches)
                {
                    string text = match.CompletionText;
                    bool directory = match.ResultType == CompletionResultType.ProviderContainer;
                    if (directory)
                    {
                        int end = text.Length;
                        if (end > 0 && (text[end - 1] == '\'' || text[end - 1] == '"')) --end;
                        if (end > 0 && text[end - 1] != '\\' && text[end - 1] != '/')
                            text = text.Insert(end, "\\");
                    }
                    fields.Add((directory ? "D" : "F") + text);
                }
                response = Encoding.UTF8.GetBytes(String.Join("\0", fields.ToArray()) + "\0");
                if (response.Length > 1024 * 1024)
                    throw new InvalidOperationException("Completion results exceed 1 MiB; narrow the prefix");
            }
        }
        catch (RuntimeException error)
        {
            status = 1;
            response = Encoding.UTF8.GetBytes(error.Message + "\0");
        }
        catch (InvalidOperationException error)
        {
            status = 1;
            response = Encoding.UTF8.GetBytes(error.Message + "\0");
        }
        writer.Write(status);
        writer.Write(0);
        writer.Write(response.Length);
        writer.Write(response);
        writer.Flush();
    }

    public static void Run(string pipeName, string directory, PSHost originalHost,
                           object profile, bool loadProfiles)
    {
        GshPowerShellHost host = new GshPowerShellHost(originalHost);
        using (NamedPipeClientStream pipe = new NamedPipeClientStream(".", pipeName, PipeDirection.InOut))
        using (Runspace runspace = RunspaceFactory.CreateRunspace(host, InitialSessionState.CreateDefault()))
        {
            pipe.Connect(30000);
            runspace.Open();
            runspace.SessionStateProxy.Path.SetLocation(directory);
            runspace.SessionStateProxy.SetVariable("PROFILE", profile);
            Console.CancelKeyPress += host.Cancel;
            try
            {
                if (host.Execute(runspace, "Set-Alias -Name ll -Value Get-ChildItem -Scope Global") != 0)
                    throw new InvalidOperationException("Could not initialize the ll alias");
                if (loadProfiles)
                {
                    PSObject profiles = PSObject.AsPSObject(profile);
                    string[] names = { "AllUsersAllHosts", "AllUsersCurrentHost",
                                       "CurrentUserAllHosts", "CurrentUserCurrentHost" };
                    foreach (string name in names)
                    {
                        PSPropertyInfo property = profiles.Properties[name];
                        string path = property == null ? null : property.Value as string;
                        if (!String.IsNullOrEmpty(path) && File.Exists(path))
                        {
                            int status = host.Execute(runspace, ". '" + path.Replace("'", "''") + "'");
                            if (status != 0 || host.exitRequested)
                                throw new InvalidOperationException("PowerShell profile failed: " + path);
                        }
                    }
                }
                using (BinaryReader reader = new BinaryReader(pipe, Encoding.UTF8, true))
                using (BinaryWriter writer = new BinaryWriter(pipe, Encoding.UTF8, true))
                {
                    Reply(writer, runspace, 0, false);
                    while (!host.exitRequested)
                    {
                        int operation;
                        try { operation = reader.ReadInt32(); }
                        catch (EndOfStreamException) { break; }
                        int length = reader.ReadInt32();
                        if (operation == 0 && length == 0) break;
                        if ((operation != 1 && operation != 2) || length < 0 || length > 65536)
                            throw new InvalidDataException("Invalid GSH request");
                        byte[] request = reader.ReadBytes(length);
                        if (request.Length != length) throw new EndOfStreamException("Truncated GSH command");
                        if (operation == 2) { Complete(writer, runspace, request); continue; }
                        int status = host.Execute(runspace, Encoding.UTF8.GetString(request));
                        Reply(writer, runspace, status, host.exitRequested);
                    }
                }
            }
            finally
            {
                Console.CancelKeyPress -= host.Cancel;
            }
        }
    }
}
