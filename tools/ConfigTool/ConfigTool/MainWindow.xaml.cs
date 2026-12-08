using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using ConfigTool.Services;
using ConfigTool.Views;

namespace ConfigTool
{
    public partial class MainWindow : Window
    {
        private const int MaxHosts = 5;
        private const int DefaultApiPort = 9100;
        private static readonly string HostsFile = Path.Combine(AppContext.BaseDirectory, "hosts.txt");

        private readonly ApiSession _api = new();
        private readonly List<string> _hosts = new();
        private ConsoleWindow? _consoleWindow;

        private SnapView? _snapView;
        private ControlView? _controlView;
        private ConfigView? _configView;

        public MainWindow()
        {
            InitializeComponent();
            LoadHosts();
            _api.ConnectedChanged += OnConnectedChanged;
            _api.Notice += OnNotice;
            SetConnected(false);
            NavList.SelectedIndex = 0;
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
                SetConnected(connected);
                if (connected)
                {
                    _ = EnsureConsoleWindow().AutoConnectAsync();
                }
                else
                {
                    _consoleWindow?.DisconnectSession("API 已断开");
                }
            });
        }

        private void OnNotice(string message)
        {
            _ = Dispatcher.InvokeAsync(() => MessageText.Text = message);
        }

        private async void Connect_Click(object sender, RoutedEventArgs e)
        {
            if (_api.IsConnected) return;
            string host = HostCombo.Text.Trim();
            if (host.Length == 0) host = "127.0.0.1";
            string token = TokenBox.Text.Trim();

            ConnectBtn.IsEnabled = false;
            MessageText.Text = $"正在连接 http://{host}:{DefaultApiPort} ...";
            string? error = await _api.ConnectAsync(host, DefaultApiPort, token);
            if (error == null)
            {
                RememberHost(host);
                MessageText.Text = $"已连接 http://{host}:{DefaultApiPort}"
                    + $"（{_api.ServerInfo.Service} {_api.ServerInfo.Version}，"
                    + $"{_api.ServerInfo.Points} 点）";
            }
            else
            {
                SetConnected(false);
                MessageText.Text = error;
            }
        }

        private void Disconnect_Click(object sender, RoutedEventArgs e)
        {
            _api.Disconnect("已手动断开");
        }

        private void SetConnected(bool connected)
        {
            ConnectBtn.IsEnabled = !connected;
            DisconnectBtn.IsEnabled = connected;
            HostCombo.IsEnabled = !connected;
            TokenBox.IsEnabled = !connected;
            StatusText.Text = connected ? "已连接" : "未连接";
            StatusText.Foreground = (Brush)FindResource(connected ? "StatusOnlineBrush" : "TextSecondaryBrush");
            StatusDot.Fill = (Brush)FindResource(connected ? "StatusOnlineBrush" : "StatusOfflineBrush");
            StatusCapsule.Background = (Brush)FindResource(connected ? "StatusOnlineBgBrush" : "StatusOfflineBgBrush");
        }

        private void NavList_SelectionChanged(object sender, System.Windows.Controls.SelectionChangedEventArgs e)
        {
            if (MainContent == null) return;
            switch (NavList.SelectedIndex)
            {
                case 0:
                    _snapView ??= new SnapView(_api);
                    MainContent.Content = _snapView;
                    break;
                case 1:
                    _controlView ??= new ControlView(_api);
                    MainContent.Content = _controlView;
                    break;
                case 2:
                    _configView ??= new ConfigView(_api);
                    MainContent.Content = _configView;
                    break;
            }
        }

        private ConsoleWindow EnsureConsoleWindow()
        {
            if (_consoleWindow == null)
            {
                string host = HostCombo.Text.Trim();
                if (host.Length == 0) host = "127.0.0.1";
                _consoleWindow = new ConsoleWindow(_api, host) { Owner = this };
            }
            return _consoleWindow;
        }

        private void Console_Click(object sender, RoutedEventArgs e)
        {
            string host = HostCombo.Text.Trim();
            if (host.Length == 0) host = "127.0.0.1";
            ConsoleWindow console = EnsureConsoleWindow();
            console.UpdateHost(host);
            console.ShowAndActivate();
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
                MessageText.Text = $"读取地址记录失败：{ex.Message}";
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
                MessageText.Text = $"保存地址记录失败：{ex.Message}";
            }
            RefreshHostItems();
            HostCombo.Text = host;
        }

        private void RefreshHostItems()
        {
            HostCombo.Items.Clear();
            foreach (string host in _hosts) HostCombo.Items.Add(host);
        }

        private void Window_Closing(object sender, System.ComponentModel.CancelEventArgs e)
        {
            _consoleWindow?.CloseForApp();
            _api.Disconnect("窗口关闭");
        }
    }
}
