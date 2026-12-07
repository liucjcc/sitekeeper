using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Media;
using ConfigTool.Services;
using ConfigTool.Views;

namespace ConfigTool
{
    public partial class MainWindow : Window
    {
        private const int MaxHosts = 5;
        private const int ConsolePort = 9000;
        private static readonly int[] Intervals = { 100, 200, 500 };
        private static readonly string HostsFile = Path.Combine(AppContext.BaseDirectory, "hosts.txt");

        private readonly ConsoleSession _session = new();
        private readonly List<string> _hosts = new();
        private readonly LogWindow _logWindow;
        private CancellationTokenSource? _autoCts;
        private volatile bool _auto;

        private SnapView? _snapView;
        private ControlView? _controlView;
        private ConfigView? _configView;
        private ApiView? _apiView;

        public MainWindow()
        {
            InitializeComponent();
            _logWindow = new LogWindow(_session);
            LoadHosts();
            _session.ConnectedChanged += OnConnectedChanged;
            _session.LineReceived += OnLineReceived;
            _session.Notice += Log;
            SetConnected(false);
            NavList.SelectedIndex = 0;
            Log("就绪：确认服务器地址后点「连接」。");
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
            }
            catch
            {
            }
        }

        private void OnConnectedChanged(bool connected)
        {
            _ = Dispatcher.InvokeAsync(() =>
            {
                if (!connected) StopAutoTest();
                SetConnected(connected);
            });
        }

        private void OnLineReceived(string line)
        {
            int length = Encoding.UTF8.GetByteCount(line);
            bool isError = line.StartsWith("ERR");
            if (!_auto || isError) Log($"<< {line}  [{length}字节]");
        }

        private async void Connect_Click(object sender, RoutedEventArgs e)
        {
            if (_session.IsConnected) return;
            string host = HostCombo.Text.Trim();
            if (host.Length == 0) host = "127.0.0.1";

            ConnectBtn.IsEnabled = false;
            Log($"正在连接 {host}:{ConsolePort} ...");
            string? error = await _session.ConnectAsync(host, ConsolePort);
            if (error == null)
            {
                _session.ResetStats();
                RememberHost(host);
                Log($"已连接 {host}:{ConsolePort}");
            }
            else
            {
                SetConnected(false);
                Log(error);
            }
        }

        private void Disconnect_Click(object sender, RoutedEventArgs e)
        {
            _session.Disconnect("已手动断开");
        }

        private void SetConnected(bool connected)
        {
            ConnectBtn.IsEnabled = !connected;
            DisconnectBtn.IsEnabled = connected;
            AutoTestBtn.IsEnabled = connected;
            HostCombo.IsEnabled = !connected;
            StatusText.Text = connected ? "已连接" : "未连接";
            StatusText.Foreground = (Brush)FindResource(connected ? "StatusOnlineBrush" : "TextSecondaryBrush");
            StatusDot.Fill = (Brush)FindResource(connected ? "StatusOnlineBrush" : "StatusOfflineBrush");
            StatusCapsule.Background = (Brush)FindResource(connected ? "StatusOnlineBgBrush" : "StatusOfflineBgBrush");
        }

        private void NavList_SelectionChanged(object sender, SelectionChangedEventArgs e)
        {
            if (MainContent == null) return;
            switch (NavList.SelectedIndex)
            {
                case 0:
                    _snapView ??= new SnapView(_session);
                    MainContent.Content = _snapView;
                    break;
                case 1:
                    _controlView ??= new ControlView(_session);
                    MainContent.Content = _controlView;
                    break;
                case 2:
                    _configView ??= new ConfigView(_session);
                    MainContent.Content = _configView;
                    break;
                case 3:
                    _apiView ??= new ApiView(_session);
                    MainContent.Content = _apiView;
                    break;
            }
        }

        private void OpenLog_Click(object sender, RoutedEventArgs e)
        {
            if (_logWindow.Owner == null) _logWindow.Owner = this;
            _logWindow.ShowAndActivate();
        }

        private void Log(string message)
        {
            _logWindow.Append(message);
        }

        private void LoadHosts()
        {
            try
            {
                if (File.Exists(HostsFile))
                {
                    foreach (string line in File.ReadAllLines(HostsFile))
                    {
                        string host = line.Trim();
                        if (host.Length > 0 && !_hosts.Contains(host)) _hosts.Add(host);
                        if (_hosts.Count >= MaxHosts) break;
                    }
                }
            }
            catch (Exception ex)
            {
                Log($"读取地址记录失败：{ex.Message}");
            }
            RefreshHostItems();
            HostCombo.Text = _hosts.Count > 0 ? _hosts[0] : "192.168.1.157";
        }

        private void RememberHost(string host)
        {
            _hosts.Remove(host);
            _hosts.Insert(0, host);
            if (_hosts.Count > MaxHosts) _hosts.RemoveRange(MaxHosts, _hosts.Count - MaxHosts);
            try
            {
                File.WriteAllLines(HostsFile, _hosts, new UTF8Encoding(false));
            }
            catch (Exception ex)
            {
                Log($"保存地址记录失败：{ex.Message}");
            }
            RefreshHostItems();
            HostCombo.Text = host;
        }

        private void RefreshHostItems()
        {
            HostCombo.Items.Clear();
            foreach (string host in _hosts) HostCombo.Items.Add(host);
        }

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
            Log("自动测试已启动：ctl do=0..3 / get snap，间隔 100/200/500ms 随机");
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
            Log("自动测试已停止");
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
                string command = random.Next(2) == 0
                    ? $"ctl do={random.Next(4)} {random.Next(2)}"
                    : "get snap";
                if (!_session.Send(command)) break;
                long sent = _session.SentCount;
                if (sent % 100 == 0)
                {
                    Log($"统计：发送 {sent}，接收 {_session.LineCount} 行，"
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

        private void Window_Closing(object sender, System.ComponentModel.CancelEventArgs e)
        {
            _autoCts?.Cancel();
            _logWindow.CloseForApp();
            _session.Disconnect("窗口关闭");
        }
    }
}
