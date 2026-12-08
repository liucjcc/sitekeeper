using System.Globalization;
using System.IO;
using System.Net.Http;
using System.Text;
using System.Text.Json;

namespace ConfigTool.Services
{
    /// <summary>HTTP/SSE API 会话：hello 验证、SSE 流解析（snap/alarm）、ctl 指令。</summary>
    public sealed class ApiSession
    {
        private HttpClient? _http;
        private CancellationTokenSource? _cts;
        private string _token = "";
        private volatile bool _connected;

        public event Action<bool>? ConnectedChanged;
        public event Action<SnapFrame>? SnapReceived;
        public event Action<AlarmEvent>? AlarmReceived;
        public event Action<string>? Notice;

        public bool IsConnected => _connected;
        public ApiServerInfo ServerInfo { get; private set; } = new();

        /// <summary>最近一次 /api/v1/control 结果（control 页与 console 预设共用）。</summary>
        public ControlInfo? LastControl { get; private set; }

        /// <returns>null 表示成功，否则为失败原因。</returns>
        public async Task<string?> ConnectAsync(string host, int port, string token)
        {
            if (_connected) return null;
            var http = new HttpClient
            {
                BaseAddress = new Uri($"http://{host}:{port}"),
                Timeout = Timeout.InfiniteTimeSpan,   // SSE 长连接不能有整体超时
            };
            _token = token;

            ApiServerInfo info;
            try
            {
                using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(5));
                using var request = CreateRequest(HttpMethod.Get, "/api/v1/hello");
                using var response = await http.SendAsync(request, cts.Token);
                string body = await response.Content.ReadAsStringAsync(cts.Token);
                if (!response.IsSuccessStatusCode)
                {
                    http.Dispose();
                    return $"验证失败：{(int)response.StatusCode} {body}";
                }
                info = ParseHello(body);
            }
            catch (OperationCanceledException)
            {
                http.Dispose();
                return "连接超时（5 秒）";
            }
            catch (Exception ex)
            {
                http.Dispose();
                return "连接失败：" + ex.Message;
            }

            _http = http;
            ServerInfo = info;
            _cts = new CancellationTokenSource();
            _connected = true;
            ConnectedChanged?.Invoke(true);
            var ct = _cts.Token;
            _ = Task.Run(() => StreamLoopAsync(ct));
            return null;
        }

        public void Disconnect(string reason)
        {
            if (!_connected) return;
            _connected = false;
            _cts?.Cancel();
            _cts?.Dispose();
            _cts = null;
            _http?.Dispose();
            _http = null;
            Notice?.Invoke(reason);
            ConnectedChanged?.Invoke(false);
        }

        /// <summary>构造带令牌头的请求（令牌为空时不加）。</summary>
        private HttpRequestMessage CreateRequest(HttpMethod method, string path)
        {
            var request = new HttpRequestMessage(method, path);
            if (_token.Length > 0)
            {
                request.Headers.TryAddWithoutValidation("Authorization", "Bearer " + _token);
            }
            return request;
        }

        /// <summary>发送 ctl 指令（cmd_id 每次新生成），请求与错误信息经 log 输出（为空时不输出）。</summary>
        /// <returns>形如 "200 {json}" 的应答；未连接或异常返回 null。</returns>
        public async Task<string?> SendCtlAsync(int doNo, int value, Action<string>? log = null)
        {
            if (!_connected || _http == null)
            {
                log?.Invoke("未连接，无法发送");
                return null;
            }
            string cmdId = Guid.NewGuid().ToString("N");
            string power = value != 0 ? "on" : "off";
            string json = JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["cmd_id"] = cmdId,
                ["do"] = doNo,
                ["power"] = power,
            });
            log?.Invoke($">> POST /api/v1/control  do={doNo} power={power}  cmd_id={cmdId}");
            try
            {
                using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(10));
                using var request = CreateRequest(HttpMethod.Post, "/api/v1/control");
                request.Content = new StringContent(json, Encoding.UTF8, "application/json");
                using var response = await _http.SendAsync(request, cts.Token);
                string body = await response.Content.ReadAsStringAsync(cts.Token);
                return $"{(int)response.StatusCode} {body}";
            }
            catch (OperationCanceledException)
            {
                log?.Invoke("指令超时（10 秒）");
                return null;
            }
            catch (Exception ex)
            {
                log?.Invoke("发送失败：" + ex.Message);
                return null;
            }
        }

        /// <summary>读取控制通道定义（DO/DI 路号 + 名称，随站点接线配置）。</summary>
        /// <returns>失败返回 null（原因经 Notice 输出）。</returns>
        public async Task<ControlInfo?> FetchControlAsync()
        {
            if (!_connected || _http == null) return null;
            try
            {
                using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(5));
                using var request = CreateRequest(HttpMethod.Get, "/api/v1/control");
                using var response = await _http.SendAsync(request, cts.Token);
                string body = await response.Content.ReadAsStringAsync(cts.Token);
                if (!response.IsSuccessStatusCode)
                {
                    Notice?.Invoke($"读取控制通道失败：{(int)response.StatusCode} {body}");
                    return null;
                }
                ControlInfo info = ParseControl(body);
                LastControl = info;
                return info;
            }
            catch (Exception ex)
            {
                Notice?.Invoke("读取控制通道失败：" + ex.Message);
                return null;
            }
        }

        /// <summary>下载网关配置文件原文，请求与错误信息经 log 输出（为空时不输出）。</summary>
        /// <returns>成功返回字节内容；失败返回 null。</returns>
        public async Task<byte[]?> DownloadConfigAsync(Action<string>? log = null)
        {
            if (!_connected || _http == null)
            {
                log?.Invoke("未连接，无法下载");
                return null;
            }
            log?.Invoke(">> GET /api/v1/config");
            try
            {
                using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(10));
                using var request = CreateRequest(HttpMethod.Get, "/api/v1/config");
                using var response = await _http.SendAsync(request, cts.Token);
                if (!response.IsSuccessStatusCode)
                {
                    string error = await response.Content.ReadAsStringAsync(cts.Token);
                    log?.Invoke($"下载失败：{(int)response.StatusCode} {error}");
                    return null;
                }
                byte[] bytes = await response.Content.ReadAsByteArrayAsync(cts.Token);
                log?.Invoke($"<< config {bytes.Length} 字节");
                return bytes;
            }
            catch (OperationCanceledException)
            {
                log?.Invoke("下载超时（10 秒）");
                return null;
            }
            catch (Exception ex)
            {
                log?.Invoke("下载失败：" + ex.Message);
                return null;
            }
        }

        /// <summary>上传配置文件（网关校验通过后保存，重启生效），请求与错误信息经 log 输出（为空时不输出）。</summary>
        /// <returns>形如 "200 {json}" 的应答；未连接或异常返回 null。</returns>
        public async Task<string?> UploadConfigAsync(string json, Action<string>? log = null)
        {
            if (!_connected || _http == null)
            {
                log?.Invoke("未连接，无法上传");
                return null;
            }
            byte[] payload = new UTF8Encoding(false).GetBytes(json);
            log?.Invoke($">> PUT /api/v1/config  [{payload.Length}字节]");
            try
            {
                using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(15));
                using var request = CreateRequest(HttpMethod.Put, "/api/v1/config");
                request.Content = new ByteArrayContent(payload);
                request.Content.Headers.TryAddWithoutValidation("Content-Type", "application/json");
                using var response = await _http.SendAsync(request, cts.Token);
                string body = await response.Content.ReadAsStringAsync(cts.Token);
                return $"{(int)response.StatusCode} {body}";
            }
            catch (OperationCanceledException)
            {
                log?.Invoke("上传超时（15 秒）");
                return null;
            }
            catch (Exception ex)
            {
                log?.Invoke("上传失败：" + ex.Message);
                return null;
            }
        }

        private async Task StreamLoopAsync(CancellationToken token)
        {
            try
            {
                using var request = CreateRequest(HttpMethod.Get, "/api/v1/stream");
                using var response = await _http!.SendAsync(
                    request, HttpCompletionOption.ResponseHeadersRead, token);
                if (!response.IsSuccessStatusCode)
                {
                    string body = await response.Content.ReadAsStringAsync(token);
                    Notice?.Invoke($"SSE 连接失败：{(int)response.StatusCode} {body}");
                    Disconnect("SSE 连接失败");
                    return;
                }
                await using var stream = await response.Content.ReadAsStreamAsync(token);
                using var reader = new StreamReader(stream, Encoding.UTF8);
                string? eventName = null;
                var data = new StringBuilder();
                while (!token.IsCancellationRequested)
                {
                    string? line = await reader.ReadLineAsync(token);
                    if (line == null) break;
                    if (line.Length == 0)
                    {
                        if (eventName != null && data.Length > 0) Dispatch(eventName, data.ToString());
                        eventName = null;
                        data.Clear();
                    }
                    else if (line[0] == ':')
                    {
                        // ping 注释帧，忽略
                    }
                    else if (line.StartsWith("event:", StringComparison.Ordinal))
                    {
                        eventName = line.Substring(6).Trim();
                    }
                    else if (line.StartsWith("data:", StringComparison.Ordinal))
                    {
                        if (data.Length > 0) data.Append('\n');
                        data.Append(line.Substring(5).TrimStart());
                    }
                }
            }
            catch (OperationCanceledException)
            {
            }
            catch (Exception ex)
            {
                if (_connected) Notice?.Invoke($"SSE 读取异常：{ex.Message}");
            }
            finally
            {
                Disconnect("SSE 流已断开");
            }
        }

        private void Dispatch(string eventName, string data)
        {
            try
            {
                if (eventName == "snap") SnapReceived?.Invoke(ParseSnap(data));
                else if (eventName == "alarm") AlarmReceived?.Invoke(ParseAlarm(data));
            }
            catch (Exception ex)
            {
                Notice?.Invoke($"SSE 解析失败（{eventName}）：{ex.Message}");
            }
        }

        private static ApiServerInfo ParseHello(string body)
        {
            using var doc = JsonDocument.Parse(body);
            var root = doc.RootElement;
            return new ApiServerInfo
            {
                Service = root.TryGetProperty("Service", out var s) ? s.GetString() ?? "" : "",
                Version = root.TryGetProperty("Version", out var v) ? v.GetString() ?? "" : "",
                Points = root.TryGetProperty("Points", out var p) ? p.GetInt32() : 0,
                Control = root.TryGetProperty("Control", out var c) && c.ValueKind == JsonValueKind.True,
            };
        }

        private static SnapFrame ParseSnap(string body)
        {
            using var doc = JsonDocument.Parse(body);
            var root = doc.RootElement;
            var frame = new SnapFrame
            {
                Seq = root.TryGetProperty("seq", out var seq) ? seq.GetInt64() : 0,
                Ts = root.TryGetProperty("ts", out var ts) ? ts.GetInt64() : 0,
            };
            if (root.TryGetProperty("points", out var points) && points.ValueKind == JsonValueKind.Array)
            {
                foreach (var item in points.EnumerateArray()) frame.Points.Add(ParsePoint(item));
            }
            if (root.TryGetProperty("computed", out var computed) && computed.ValueKind == JsonValueKind.Array)
            {
                foreach (var item in computed.EnumerateArray()) frame.Computed.Add(ParsePoint(item));
            }
            if (root.TryGetProperty("control", out var control) && control.ValueKind == JsonValueKind.Object)
            {
                frame.HasControl = true;
                frame.DoMask = control.TryGetProperty("do_mask", out var dm) ? dm.GetInt32() : 0;
                frame.DiMask = control.TryGetProperty("di_mask", out var im) ? im.GetInt32() : 0;
                ReadBits(control, "do", frame.Do);
                ReadBits(control, "di", frame.Di);
            }
            return frame;
        }

        private static void ReadBits(JsonElement control, string name, bool[] bits)
        {
            if (!control.TryGetProperty(name, out var arr) || arr.ValueKind != JsonValueKind.Array) return;
            int count = Math.Min(bits.Length, arr.GetArrayLength());
            for (int i = 0; i < count; ++i)
            {
                bits[i] = arr[i].TryGetProperty("value", out var v) && v.GetInt32() != 0;
            }
        }

        private static SnapPoint ParsePoint(JsonElement item)
        {
            return new SnapPoint
            {
                Id = item.TryGetProperty("id", out var id) ? id.GetInt64().ToString() : "",
                Name = item.TryGetProperty("name", out var n) ? n.GetString() ?? "" : "",
                Label = item.TryGetProperty("label", out var l) ? l.GetString() ?? "" : "",
                Value = item.TryGetProperty("value", out var v) ? FormatNumber(v.GetDouble()) : "",
                Unit = item.TryGetProperty("unit", out var u) ? u.GetString() ?? "" : "",
                Quality = item.TryGetProperty("quality", out var q) ? q.GetString() ?? "" : "",
                Ts = item.TryGetProperty("ts", out var t) ? FormatTime(t.GetInt64()) : "",
            };
        }

        private static ControlInfo ParseControl(string body)
        {
            using var doc = JsonDocument.Parse(body);
            var root = doc.RootElement;
            var info = new ControlInfo
            {
                Model = root.TryGetProperty("model", out var m) ? m.GetString() ?? "" : "",
            };
            if (root.TryGetProperty("do", out var doArr) && doArr.ValueKind == JsonValueKind.Array)
            {
                foreach (var item in doArr.EnumerateArray()) info.Do.Add(ParseChannel(item, "do_no"));
            }
            if (root.TryGetProperty("di", out var diArr) && diArr.ValueKind == JsonValueKind.Array)
            {
                foreach (var item in diArr.EnumerateArray()) info.Di.Add(ParseChannel(item, "di_no"));
            }
            return info;
        }

        private static ControlChannel ParseChannel(JsonElement item, string noKey)
        {
            var ch = new ControlChannel
            {
                No = item.TryGetProperty(noKey, out var n) ? n.GetInt32() : 0,
                Name = item.TryGetProperty("name", out var name) ? name.GetString() ?? "" : "",
                Label = item.TryGetProperty("label", out var label) ? label.GetString() ?? "" : "",
            };
            if (item.TryGetProperty("status", out var status) && status.ValueKind == JsonValueKind.Object)
            {
                // 网关按数值键上报显示文本：{"1": "开文本", "0": "关文本"}
                ch.OnText = status.TryGetProperty("1", out var on) ? on.GetString() ?? "" : "";
                ch.OffText = status.TryGetProperty("0", out var off) ? off.GetString() ?? "" : "";
            }
            return ch;
        }

        private static AlarmEvent ParseAlarm(string body)
        {
            using var doc = JsonDocument.Parse(body);
            var root = doc.RootElement;
            var ev = new AlarmEvent
            {
                TagId = root.TryGetProperty("tag_id", out var id) ? id.GetInt64() : 0,
                Name = root.TryGetProperty("name", out var n) ? n.GetString() ?? "" : "",
                Label = root.TryGetProperty("label", out var l) ? l.GetString() ?? "" : "",
                Level = root.TryGetProperty("level", out var lv) ? lv.GetString() ?? "" : "",
                Value = root.TryGetProperty("value", out var v) ? FormatNumber(v.GetDouble()) : "",
            };
            long ts = root.TryGetProperty("ts", out var t) ? t.GetInt64() : 0;
            ev.Ts = ts > 0 ? FormatTime(ts) : DateTime.Now.ToString("HH:mm:ss");
            return ev;
        }

        private static string FormatNumber(double value)
        {
            return value.ToString("0.######", CultureInfo.InvariantCulture);
        }

        private static string FormatTime(long epochMs)
        {
            if (epochMs <= 0) return "";
            return DateTimeOffset.FromUnixTimeMilliseconds(epochMs).ToLocalTime()
                .ToString("HH:mm:ss");
        }
    }

    public sealed class ApiServerInfo
    {
        public string Service { get; set; } = "";
        public string Version { get; set; } = "";
        public int Points { get; set; }
        public bool Control { get; set; }
    }

    public sealed class ControlInfo
    {
        public string Model { get; set; } = "";
        public List<ControlChannel> Do { get; } = new();
        public List<ControlChannel> Di { get; } = new();
    }

    public sealed class ControlChannel
    {
        public int No { get; set; }
        public string Name { get; set; } = "";
        public string Label { get; set; } = "";
        public string OnText { get; set; } = "";
        public string OffText { get; set; } = "";

        /// <summary>显示名：优先 label，回退 name。</summary>
        public string Display => Label.Length > 0 ? Label : Name;
    }

    public sealed class SnapPoint
    {
        public string Id { get; set; } = "";
        public string Name { get; set; } = "";
        public string Label { get; set; } = "";
        public string Value { get; set; } = "";
        public string Unit { get; set; } = "";
        public string Quality { get; set; } = "";
        public string Ts { get; set; } = "";
    }

    public sealed class SnapFrame
    {
        public long Seq { get; set; }
        public long Ts { get; set; }
        public bool HasControl { get; set; }
        public int DoMask { get; set; }
        public int DiMask { get; set; }
        public bool[] Do { get; } = new bool[8];
        public bool[] Di { get; } = new bool[8];
        public List<SnapPoint> Points { get; } = new();
        public List<SnapPoint> Computed { get; } = new();
    }

    public sealed class AlarmEvent
    {
        public long TagId { get; set; }
        public string Name { get; set; } = "";
        public string Label { get; set; } = "";
        public string Level { get; set; } = "";
        public string Value { get; set; } = "";
        public string Ts { get; set; } = "";
    }
}
