using System.IO;
using System.Net.Sockets;
using System.Text;

namespace ConfigTool.Services
{
    /// <summary>console TCP 会话：连接、收发、配置传输状态机、快照采集。</summary>
    public sealed class ConsoleSession
    {
        private TcpClient? _client;
        private StreamWriter? _writer;
        private CancellationTokenSource? _cts;

        private volatile bool _connected;
        private volatile bool _transferring;

        private int _configRemaining;
        private readonly List<byte> _configBytes = new();

        private volatile bool _expectSnap;
        private volatile bool _capturingSnap;
        private readonly List<string> _snapLines = new();

        private long _sentCount;
        private long _lineCount;
        private long _errCount;

        public event Action<bool>? ConnectedChanged;
        public event Action<string>? LineReceived;
        public event Action<string>? Notice;
        public event Action? StatsChanged;
        public event Action<bool>? TransferBusyChanged;
        public event Action<byte[]>? ConfigDownloadCompleted;
        public event Action<IReadOnlyList<string>>? SnapReceived;

        public bool IsConnected => _connected;
        public string ConnectedHost { get; private set; } = "";
        public bool IsTransferring => _transferring;
        public long SentCount => Interlocked.Read(ref _sentCount);
        public long LineCount => Interlocked.Read(ref _lineCount);
        public long ErrCount => Interlocked.Read(ref _errCount);

        public void ResetStats()
        {
            Interlocked.Exchange(ref _sentCount, 0);
            Interlocked.Exchange(ref _lineCount, 0);
            Interlocked.Exchange(ref _errCount, 0);
            StatsChanged?.Invoke();
        }

        /// <returns>null 表示成功，否则为失败原因。</returns>
        public async Task<string?> ConnectAsync(string host, int port)
        {
            if (_connected) return null;
            var client = new TcpClient();
            try
            {
                using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(5));
                await client.ConnectAsync(host, port, timeout.Token);
            }
            catch (OperationCanceledException)
            {
                client.Dispose();
                return "连接超时（5 秒）";
            }
            catch (Exception ex)
            {
                client.Dispose();
                return "连接失败：" + ex.Message;
            }

            _client = client;
            _writer = new StreamWriter(client.GetStream(), new UTF8Encoding(false))
            {
                NewLine = "\r\n",
                AutoFlush = true,
            };
            _cts = new CancellationTokenSource();
            _connected = true;
            ConnectedHost = host;
            ConnectedChanged?.Invoke(true);
            var token = _cts.Token;
            _ = Task.Run(() => ReadLoopAsync(client.GetStream(), token));
            return null;
        }

        public void Disconnect(string reason)
        {
            if (!_connected) return;
            _connected = false;
            _transferring = false;
            _configRemaining = 0;
            _configBytes.Clear();
            _expectSnap = false;
            _capturingSnap = false;
            _snapLines.Clear();
            _cts?.Cancel();
            try { _client?.Close(); } catch { }
            _cts?.Dispose();
            _cts = null;
            _writer = null;
            _client = null;
            Notice?.Invoke(reason);
            TransferBusyChanged?.Invoke(false);
            ConnectedChanged?.Invoke(false);
        }

        public bool Send(string command)
        {
            if (!_connected || _writer == null)
            {
                Notice?.Invoke("未连接，无法发送");
                return false;
            }
            if (_transferring)
            {
                Notice?.Invoke("正在下载配置，请稍候");
                return false;
            }
            try
            {
                Notice?.Invoke(">> " + command);
                _writer.WriteLine(command);
                Interlocked.Increment(ref _sentCount);
                StatsChanged?.Invoke();
                return true;
            }
            catch (Exception ex)
            {
                Notice?.Invoke("发送失败：" + ex.Message);
                Disconnect("连接已断开");
                return false;
            }
        }

        /// <summary>静默请求快照（不写日志），应答由 SnapReceived 提供。</summary>
        public void RequestSnap()
        {
            if (!_connected || _writer == null || _transferring) return;
            try
            {
                _expectSnap = true;
                _writer.WriteLine("get snap");
                Interlocked.Increment(ref _sentCount);
                StatsChanged?.Invoke();
            }
            catch (Exception ex)
            {
                Notice?.Invoke("发送失败：" + ex.Message);
                Disconnect("连接已断开");
            }
        }

        public bool SendConfig(byte[] payload)
        {
            if (!_connected || _writer == null || _client == null)
            {
                Notice?.Invoke("未连接，无法发送");
                return false;
            }
            if (_transferring)
            {
                Notice?.Invoke("正在下载配置，请稍候");
                return false;
            }
            string header = $"put config {payload.Length}";
            try
            {
                Notice?.Invoke($">> {header}  [{payload.Length}字节]");
                NetworkStream stream = _client.GetStream();
                byte[] headerBytes = Encoding.UTF8.GetBytes(header + "\r\n");
                stream.Write(headerBytes, 0, headerBytes.Length);
                stream.Write(payload, 0, payload.Length);
                stream.Flush();
                Interlocked.Increment(ref _sentCount);
                StatsChanged?.Invoke();
                return true;
            }
            catch (Exception ex)
            {
                Notice?.Invoke("发送失败：" + ex.Message);
                Disconnect("连接已断开");
                return false;
            }
        }

        private async Task ReadLoopAsync(NetworkStream stream, CancellationToken token)
        {
            var buffer = new byte[4096];
            var pending = new List<byte>();
            try
            {
                while (true)
                {
                    int received = await stream.ReadAsync(buffer, 0, buffer.Length, token);
                    if (received == 0) break;
                    for (int i = 0; i < received; ++i)
                    {
                        byte b = buffer[i];
                        if (_configRemaining > 0)
                        {
                            _configBytes.Add(b);
                            if (--_configRemaining == 0) FinishConfigDownload();
                            continue;
                        }
                        if (b == (byte)'\n')
                        {
                            HandleLine(pending);
                            pending.Clear();
                        }
                        else
                        {
                            pending.Add(b);
                        }
                    }
                }
                if (pending.Count > 0) HandleLine(pending);
            }
            catch (OperationCanceledException)
            {
            }
            catch (Exception ex)
            {
                Notice?.Invoke($"读取异常：{ex.Message}");
            }
            finally
            {
                Disconnect("连接已断开");
            }
        }

        private void HandleLine(List<byte> raw)
        {
            int length = raw.Count;
            if (length > 0 && raw[length - 1] == (byte)'\r') --length;
            string line = Encoding.UTF8.GetString(raw.ToArray(), 0, length);
            Interlocked.Increment(ref _lineCount);

            if (_capturingSnap)
            {
                _snapLines.Add(line);
                if (line == "END")
                {
                    _capturingSnap = false;
                    SnapReceived?.Invoke(_snapLines.ToArray());
                }
                StatsChanged?.Invoke();
                return;
            }

            const string snapPrefix = "OK snap ";
            if (_expectSnap && line.StartsWith(snapPrefix))
            {
                _expectSnap = false;
                _capturingSnap = true;
                _snapLines.Clear();
                StatsChanged?.Invoke();
                return;
            }

            bool isError = line.StartsWith("ERR");
            if (isError) Interlocked.Increment(ref _errCount);

            const string configPrefix = "OK config ";
            if (line.StartsWith(configPrefix)
                && int.TryParse(line.AsSpan(configPrefix.Length), out int size) && size >= 0)
            {
                _transferring = true;
                _configBytes.Clear();
                TransferBusyChanged?.Invoke(true);
                LineReceived?.Invoke(line);
                StatsChanged?.Invoke();
                if (size == 0) FinishConfigDownload();
                else _configRemaining = size;
                return;
            }
            if (_transferring && isError)
            {
                _transferring = false;
                TransferBusyChanged?.Invoke(false);
                LineReceived?.Invoke(line);
                StatsChanged?.Invoke();
                return;
            }
            LineReceived?.Invoke(line);
            StatsChanged?.Invoke();
        }

        private void FinishConfigDownload()
        {
            byte[] bytes = _configBytes.ToArray();
            _configBytes.Clear();
            _configRemaining = 0;
            _transferring = false;
            TransferBusyChanged?.Invoke(false);
            ConfigDownloadCompleted?.Invoke(bytes);
            StatsChanged?.Invoke();
        }
    }
}
