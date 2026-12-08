using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using ConfigTool.Services;
using ConfigTool.Views;

namespace ConfigTool
{
    /// <summary>Console 对话框：独立 TCP 连接，预设命令 + 手动编辑 + 应答日志 + 自动稳定性测试。</summary>
    public partial class ConsoleWindow : Window
    {
        private const int DefaultConsolePort = 9000;
        private static readonly int[] Intervals = { 100, 200, 500 };
        private static readonly Color BackColor = Color.FromRgb(0x1E, 0x1E, 0x1E);

        private readonly ApiSession _api;
        private readonly ConsoleSession _session = new();
        private readonly LogView _logView;
        private bool _allowClose;
        private CancellationTokenSource? _autoCts;
        private volatile bool _auto;

        public ConsoleWindow(ApiSession api, string host)
        {
            InitializeComponent();
            _api = api;
            HostCombo.Text = host;
            _logView = new LogView(_session);
            LogHost.Children.Add(_logView);
            _session.ConnectedChanged += OnSessionConnectedChanged;
            _session.Notice += Append;
            _session.LineReceived += OnLineReceived;
            _api.ConnectedChanged += OnApiConnectedChanged;
            CommandCombo.AddHandler(TextBox.TextChangedEvent,
                new TextChangedEventHandler(CommandCombo_TextChanged));
            BuildPresets();
            SetConnected(false);
            Append("就绪：连接 console 服务（默认端口 9000）。");
            if (_api.IsConnected) _ = RefreshPresetsAsync();
            new WindowInteropHelper(this).EnsureHandle();
        }

        [DllImport("dwmapi.dll")]
        private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attribute, ref int value, int size);

        protected override void OnSourceInitialized(EventArgs e)
        {
            base.OnSourceInitialized(e);
            try
            {
                IntPtr handle = new WindowInteropHelper(this).Handle;
                int dark = 1;
                if (DwmSetWindowAttribute(handle, 20, ref dark, sizeof(int)) != 0)
                {
                    DwmSetWindowAttribute(handle, 19, ref dark, sizeof(int));
                }
                int captionColor = 0x00202020;
                DwmSetWindowAttribute(handle, 35, ref captionColor, sizeof(int));
                if (PresentationSource.FromVisual(this) is HwndSource source
                    && source.CompositionTarget != null)
                {
                    source.CompositionTarget.BackgroundColor = BackColor;
                }
            }
            catch
            {
            }
        }

        public void ShowAndActivate()
        {
            if (!IsVisible)
            {
                CenterOnOwner();
                Show();
                return;
            }
            if (WindowState == WindowState.Minimized) WindowState = WindowState.Normal;
            Activate();
        }

        public void CloseForApp()
        {
            _allowClose = true;
            _autoCts?.Cancel();
            _session.Disconnect("窗口关闭");
            Close();
        }

        /// <summary>未连接时同步主窗口当前网关地址。</summary>
        public void UpdateHost(string host)
        {
            if (_session.IsConnected) return;
            HostCombo.Text = host;
        }

        /// <summary>主连接建立后自动连接 console（失败信息写入本窗口日志）。</summary>
        public Task AutoConnectAsync()
        {
            return _session.IsConnected ? Task.CompletedTask : ConnectConsoleAsync(true);
        }

        /// <summary>主连接断开时同步断开 console。</summary>
        public void DisconnectSession(string reason)
        {
            _session.Disconnect(reason);
        }

        private void CenterOnOwner()
        {
            Window? owner = Owner;
            if (owner == null || owner.WindowState == WindowState.Minimized) return;
            Left = owner.Left + (owner.ActualWidth - Width) / 2;
            Top = owner.Top + (owner.ActualHeight - Height) / 2;
        }

        protected override void OnClosing(CancelEventArgs e)
        {
            if (!_allowClose)
            {
                e.Cancel = true;
                Hide();
            }
            base.OnClosing(e);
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

        private async void Connect_Click(object sender, RoutedEventArgs e)
        {
            if (!_session.IsConnected) await ConnectConsoleAsync(false);
        }

        private async Task ConnectConsoleAsync(bool auto)
        {
            string host = HostCombo.Text.Trim();
            if (host.Length == 0) host = "127.0.0.1";
            if (!int.TryParse(PortBox.Text.Trim(), out int port) || port <= 0 || port > 65535)
            {
                port = DefaultConsolePort;
                PortBox.Text = port.ToString();
            }
            ConnectBtn.IsEnabled = false;
            Append(auto ? $"自动连接 {host}:{port} ..." : $"正在连接 {host}:{port} ...");
            string? error = await _session.ConnectAsync(host, port);
            if (error == null)
            {
                _session.ResetStats();
                Append($"已连接 {host}:{port}");
            }
            else
            {
                SetConnected(false);
                Append(auto ? "console 自动连接失败：" + error : error);
            }
        }

        private void Disconnect_Click(object sender, RoutedEventArgs e)
        {
            _session.Disconnect("已手动断开");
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
            ConnectBtn.IsEnabled = !connected;
            DisconnectBtn.IsEnabled = connected;
            AutoTestBtn.IsEnabled = connected;
            HostCombo.IsEnabled = !connected;
            PortBox.IsEnabled = !connected;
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
