using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using ConfigTool.Services;

namespace ConfigTool.Views
{
    /// <summary>Console 组件：随主连接自动连接 console TCP，预设命令 + 手动编辑 + 应答日志 + 自动稳定性测试。</summary>
    public partial class ConsoleView : UserControl
    {
        private const int DefaultConsolePort = 9000;
        private static readonly int[] Intervals = { 100, 200, 500 };

        private readonly ApiSession _api;
        private readonly ConsoleSession _session = new();
        private readonly LogView _logView;
        private CancellationTokenSource? _autoCts;
        private volatile bool _auto;

        public ConsoleView(ApiSession api)
        {
            InitializeComponent();
            _api = api;
            _logView = new LogView(_session);
            LogHost.Children.Add(_logView);
            _session.ConnectedChanged += OnSessionConnectedChanged;
            _session.Notice += Append;
            _session.LineReceived += OnLineReceived;
            _api.ConnectedChanged += OnApiConnectedChanged;
            CommandCombo.AddHandler(TextBox.TextChangedEvent,
                new TextChangedEventHandler(CommandCombo_TextChanged));
            BuildPresets();
            SetConnected(_session.IsConnected);
            Append("就绪：随主界面连接自动连接 console 服务（端口 9000）。");
            if (_api.IsConnected) _ = RefreshPresetsAsync();
        }

        /// <summary>主连接建立后自动连接 console（失败信息写入本组件日志）。</summary>
        public Task AutoConnectAsync(string host)
        {
            return _session.IsConnected ? Task.CompletedTask : ConnectConsoleAsync(host);
        }

        /// <summary>主连接断开时同步断开 console。</summary>
        public void DisconnectSession(string reason)
        {
            _session.Disconnect(reason);
        }

        private void Append(string message)
        {
            if (!Dispatcher.CheckAccess())
            {
                _ = Dispatcher.InvokeAsync(() => Append(message));
                return;
            }
            _logView.Append(message);
        }

        // ---- 命令预设 ----

        private void BuildPresets()
        {
            string text = CommandCombo.Text;
            CommandCombo.Items.Clear();
            foreach (string command in new[]
                     { "help", "get snap", "get sys", "get control", "get alarm" })
            {
                CommandCombo.Items.Add(command);
            }
            ControlInfo? info = _api.LastControl;
            if (info != null)
            {
                foreach (ControlChannel ch in info.Do)
                {
                    CommandCombo.Items.Add($"ctl do={ch.No} 1");
                    CommandCombo.Items.Add($"ctl do={ch.No} 0");
                }
            }
            CommandCombo.Text = text;
        }

        private async Task RefreshPresetsAsync()
        {
            await _api.FetchControlAsync();
            BuildPresets();
        }

        private void OnApiConnectedChanged(bool connected)
        {
            if (!connected) return;
            _ = Dispatcher.InvokeAsync(async () => await RefreshPresetsAsync());
        }

        private void CommandCombo_KeyDown(object sender, KeyEventArgs e)
        {
            if (e.Key != Key.Enter) return;
            SendCommand();
            e.Handled = true;
        }

        private void CommandCombo_TextChanged(object sender, TextChangedEventArgs e)
        {
            CommandHint.Visibility = string.IsNullOrEmpty(CommandCombo.Text)
                ? Visibility.Visible
                : Visibility.Collapsed;
        }

        private void Send_Click(object sender, RoutedEventArgs e) => SendCommand();

        private void SendCommand()
        {
            string command = CommandCombo.Text.Trim();
            if (command.Length == 0) return;
            _session.Send(command);
        }

        // ---- 连接 ----

        private async Task ConnectConsoleAsync(string host)
        {
            if (host.Length == 0) host = "127.0.0.1";
            int port = DefaultConsolePort;
            Append($"自动连接 {host}:{port} ...");
            string? error = await _session.ConnectAsync(host, port);
            if (error == null)
            {
                _session.ResetStats();
                Append($"已连接 {host}:{port}");
            }
            else
            {
                SetConnected(false);
                Append("console 自动连接失败：" + error);
            }
        }

        private void OnSessionConnectedChanged(bool connected)
        {
            _ = Dispatcher.InvokeAsync(() =>
            {
                if (!connected) StopAutoTest();
                SetConnected(connected);
            });
        }

        private void SetConnected(bool connected)
        {
            AutoTestBtn.IsEnabled = connected;
            StatusText.Text = connected ? "已连接" : "未连接";
            StatusText.Foreground = (Brush)FindResource(connected ? "StatusOnlineBrush" : "TextSecondaryBrush");
            StatusDot.Fill = (Brush)FindResource(connected ? "StatusOnlineBrush" : "StatusOfflineBrush");
            StatusCapsule.Background = (Brush)FindResource(connected ? "StatusOnlineBgBrush" : "StatusOfflineBgBrush");
        }

        // ---- 应答日志 ----

        private void OnLineReceived(string line)
        {
            int length = Encoding.UTF8.GetByteCount(line);
            bool isError = line.StartsWith("ERR");
            if (!_auto || isError) Append($"<< {line}  [{length}字节]");
        }

        // ---- 自动稳定性测试 ----

        private void AutoTest_Click(object sender, RoutedEventArgs e)
        {
            if (_auto) StopAutoTest();
            else StartAutoTest();
        }

        private void StartAutoTest()
        {
            if (!_session.IsConnected || _auto) return;
            _autoCts = new CancellationTokenSource();
            _auto = true;
            _session.ResetStats();
            AutoTestBtn.Content = "停止自动测试";
            Append("自动测试已启动：ctl（配置通道）/ get snap，间隔 100/200/500ms 随机");
            var token = _autoCts.Token;
            _ = Task.Run(() => AutoTestLoopAsync(token));
        }

        private void StopAutoTest()
        {
            if (!_auto) return;
            _auto = false;
            _autoCts?.Cancel();
            _autoCts = null;
            AutoTestBtn.Content = "开始自动测试";
            Append("自动测试已停止");
        }

        private int[] AutoDoNumbers()
        {
            ControlInfo? info = _api.LastControl;
            if (info != null && info.Do.Count > 0)
            {
                return info.Do.Select(ch => ch.No).ToArray();
            }
            return new[] { 0, 1, 2, 3 };
        }

        private async Task AutoTestLoopAsync(CancellationToken token)
        {
            var random = new Random();
            while (!token.IsCancellationRequested && _session.IsConnected)
            {
                if (_session.IsTransferring)
                {
                    try
                    {
                        await Task.Delay(200, token);
                    }
                    catch (OperationCanceledException)
                    {
                        break;
                    }
                    continue;
                }
                int[] dos = AutoDoNumbers();
                string command = random.Next(2) == 0
                    ? $"ctl do={dos[random.Next(dos.Length)]} {random.Next(2)}"
                    : "get snap";
                if (!_session.Send(command)) break;
                long sent = _session.SentCount;
                if (sent % 100 == 0)
                {
                    Append($"统计：发送 {sent}，接收 {_session.LineCount} 行，"
                        + $"ERR {_session.ErrCount}");
                }
                try
                {
                    await Task.Delay(Intervals[random.Next(Intervals.Length)], token);
                }
                catch (OperationCanceledException)
                {
                    break;
                }
            }
        }
    }
}
