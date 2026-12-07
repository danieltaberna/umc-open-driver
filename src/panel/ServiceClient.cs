using System.Diagnostics;
using System.IO.MemoryMappedFiles;
using System.IO.Pipes;
using System.Text;
using System.Text.Json;

namespace Umc22Panel;

/// <summary>Control connection to umc22svc: one request line in, one response line out.</summary>
public sealed class ServiceClient : IDisposable
{
    private const string PipeName = "umc22.v1";
    private readonly object _lock = new();
    private NamedPipeClientStream? _pipe;

    public bool Connect()
    {
        for (int attempt = 0; attempt < 2; attempt++)
        {
            try
            {
                var pipe = new NamedPipeClientStream(".", PipeName, PipeDirection.InOut);
                pipe.Connect(attempt == 0 ? 300 : 4000);
                pipe.ReadMode = PipeTransmissionMode.Message;
                _pipe = pipe;
                return true;
            }
            catch (TimeoutException)
            {
                if (attempt == 0) StartService();
            }
            catch (IOException)
            {
                if (attempt == 0) StartService();
            }
        }
        return false;
    }

    private static void StartService()
    {
        var exe = Path.Combine(AppContext.BaseDirectory, "umc22svc.exe");
        if (!File.Exists(exe)) exe = Path.Combine(AppContext.BaseDirectory, "..", "umc22svc.exe");
        if (File.Exists(exe)) Process.Start(new ProcessStartInfo(exe) { UseShellExecute = true });
    }

    /// <summary>Sends a request; returns the payload after "ok " or null on "err ...".</summary>
    public string? Request(string line, out string? error)
    {
        error = null;
        lock (_lock)
        {
            try
            {
                if (_pipe is null || !_pipe.IsConnected)
                {
                    if (!Connect()) { error = "umc22svc is not running"; return null; }
                }
                var bytes = Encoding.UTF8.GetBytes(line);
                _pipe!.Write(bytes, 0, bytes.Length);
                _pipe.Flush();
                using var ms = new MemoryStream();
                var buf = new byte[8192];
                do
                {
                    int n = _pipe.Read(buf, 0, buf.Length);
                    if (n == 0) break;
                    ms.Write(buf, 0, n);
                } while (!_pipe.IsMessageComplete);
                var resp = Encoding.UTF8.GetString(ms.ToArray());
                if (resp.StartsWith("ok", StringComparison.Ordinal)) return resp.Length > 3 ? resp[3..] : "";
                error = resp.StartsWith("err ", StringComparison.Ordinal) ? resp[4..] : resp;
                return null;
            }
            catch (IOException ex)
            {
                _pipe?.Dispose();
                _pipe = null;
                error = ex.Message;
                return null;
            }
        }
    }

    public string? Request(string line) => Request(line, out _);

    public JsonDocument? RequestJson(string line)
    {
        var r = Request(line);
        if (string.IsNullOrEmpty(r)) return null;
        try { return JsonDocument.Parse(r); } catch (JsonException) { return null; }
    }

    public void Dispose() => _pipe?.Dispose();
}

/// <summary>
/// Read-only view of the service's shared block, used for meters and live counters. The offsets
/// come from the service's "layout" reply, so this never has to mirror the C++ struct.
/// Writing the heartbeat tells the service to compute meters; when the panel is hidden or closed
/// the heartbeat goes stale and metering costs the engine nothing.
/// </summary>
public sealed class SharedState : IDisposable
{
    private readonly MemoryMappedFile _map;
    private readonly MemoryMappedViewAccessor _view;
    private readonly int _state, _rate, _block, _blocks, _xruns, _dsp, _heartbeat, _meters, _stride, _meterCount;

    private SharedState(MemoryMappedFile map, MemoryMappedViewAccessor view, JsonElement layout)
    {
        _map = map;
        _view = view;
        _state = layout.GetProperty("state").GetInt32();
        _rate = layout.GetProperty("sampleRate").GetInt32();
        _block = layout.GetProperty("blockFrames").GetInt32();
        _blocks = layout.GetProperty("blockCounter").GetInt32();
        _xruns = layout.GetProperty("engineXruns").GetInt32();
        _dsp = layout.GetProperty("dspLoad").GetInt32();
        _heartbeat = layout.GetProperty("heartbeat").GetInt32();
        _meters = layout.GetProperty("meters").GetInt32();
        _stride = layout.GetProperty("meterStride").GetInt32();
        _meterCount = layout.GetProperty("meterCount").GetInt32();
    }

    public static SharedState? Open(ServiceClient client)
    {
        using var layout = client.RequestJson("layout");
        if (layout is null) return null;
        try
        {
            var map = MemoryMappedFile.OpenExisting(@"Local\umc22.engine.v2", MemoryMappedFileRights.ReadWrite);
            var view = map.CreateViewAccessor(0, layout.RootElement.GetProperty("size").GetInt64());
            return new SharedState(map, view, layout.RootElement.Clone());
        }
        catch (IOException) { return null; }
        catch (UnauthorizedAccessException) { return null; }
    }

    public string State => _view.ReadUInt32(_state) switch { 0 => "Idle", 1 => "Running", 2 => "No device", _ => "Error" };
    public bool Running => _view.ReadUInt32(_state) == 1;
    public uint SampleRate => _view.ReadUInt32(_rate);
    public uint BlockFrames => _view.ReadUInt32(_block);
    public uint Blocks => _view.ReadUInt32(_blocks);
    public uint Xruns => _view.ReadUInt32(_xruns);
    public float DspLoad => _view.ReadSingle(_dsp);
    public int MeterCount => _meterCount;

    public void Heartbeat() => _view.Write(_heartbeat, (ulong)Environment.TickCount64);

    public (float Peak, float Rms, uint Clips) Meter(int index)
    {
        long o = _meters + (long)index * _stride;
        return (_view.ReadSingle(o), _view.ReadSingle(o + 4), _view.ReadUInt32(o + 8));
    }

    public void Dispose()
    {
        _view.Dispose();
        _map.Dispose();
    }
}
