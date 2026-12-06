using System.IO;
using System.Net.Sockets;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Media;

namespace ConfigTool
{
    public partial class MainWindow : Window
    {
        private static readonly Brush LogTimeBrush = FrozenBrush("#64748B");
        private static readonly Brush LogCommandBrush = FrozenBrush("#38BDF8");
        private static readonly Brush LogRecvBrush = FrozenBrush("#CBD5E1");
        private static readonly Brush LogOkBrush = FrozenBrush("#4ADE80");
        private static readonly Brush LogErrorBrush = FrozenBrush("#F87171");
        private static readonly Brush LogInfoBrush = FrozenBrush("#94A3B8");

        private TcpClient? _client;
        private StreamWriter? _writer;
        private CancellationTokenSource? _cts;
        private bool _connected;

        public MainWindow()
        {
            InitializeComponent();
            for (int i = 0; i < 8; ++i) DoCombo.Items.Add($"DO{i}");
            DoCombo.SelectedIndex = 0;
            ValueCombo.Items.Add("0 断开");
            ValueCombo.Items.Add("1 闭合");
            ValueCombo.SelectedIndex = 0;
            SetConnected(false);
            Log("就绪：确认服务器地址后点「连接」。");
        }

        private async void Connect_Click(object sender, RoutedEventArgs e)
        {
            if (_connected) return;
            string host = HostBox.Text.Trim();
            if (host.Length == 0) host = "127.0.0.1";
            if (!int.TryParse(PortBox.Text.Trim(), out int port) || port < 1 || port > 65535)
            {
                MessageBox.Show(this, "端口须为 1..65535", "提示");
                return;
            }

            ConnectBtn.IsEnabled = false;
            Log($"正在连接 {host}:{port} ...");
            var client = new TcpClient();
            try
            {
                using (var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(5)))
                {
                    await client.ConnectAsync(host, port, timeout.Token);
                }
                _client = client;
                _writer = new StreamWriter(client.GetStream(), new UTF8Encoding(false))
                {
                    NewLine = "\r\n",
                    AutoFlush = true,
                };
                _cts = new CancellationTokenSource();
                _connected = true;
                SetConnected(true);
                Log($"已连接 {host}:{port}");
                var token = _cts.Token;
                _ = Task.Run(() => ReadLoopAsync(client.GetStream(), token));
            }
            catch (OperationCanceledException)
            {
                client.Dispose();
                SetConnected(false);
                Log("连接超时（5 秒）");
            }
            catch (Exception ex)
            {
                client.Dispose();
                SetConnected(false);
                Log($"连接失败：{ex.Message}");
            }
        }

        private async Task ReadLoopAsync(NetworkStream stream, CancellationToken token)
        {
            using var reader = new StreamReader(stream, Encoding.UTF8);
            try
            {
                while (true)
                {
                    string? line = await reader.ReadLineAsync(token);
                    if (line == null) break;
                    Log($"<< {line}");
                }
            }
            catch (OperationCanceledException)
            {
            }
            catch (Exception ex)
            {
                Log($"读取异常：{ex.Message}");
            }
            finally
            {
                if (!Dispatcher.HasShutdownStarted) _ = Dispatcher.InvokeAsync(() => HandleConnectionLost("连接已断开"));
            }
        }

        private void Disconnect_Click(object sender, RoutedEventArgs e)
        {
            if (!_connected) return;
            HandleConnectionLost("已手动断开");
        }

        private void HandleConnectionLost(string reason)
        {
            if (!_connected) return;
            _connected = false;
            _cts?.Cancel();
            try { _client?.Close(); } catch { }
            _cts?.Dispose();
            _cts = null;
            _writer = null;
            _client = null;
            SetConnected(false);
            Log(reason);
        }

        private void Log(string message)
        {
            if (!Dispatcher.CheckAccess())
            {
                _ = Dispatcher.InvokeAsync(() => Log(message));
                return;
            }
            var paragraph = new Paragraph { Margin = new Thickness(0) };
            paragraph.Inlines.Add(new Run($"{DateTime.Now:HH:mm:ss} ") { Foreground = LogTimeBrush });
            paragraph.Inlines.Add(new Run(message) { Foreground = ClassifyBrush(message) });
            LogBox.Document.Blocks.Add(paragraph);
            while (LogBox.Document.Blocks.Count > 2500)
            {
                LogBox.Document.Blocks.Remove(LogBox.Document.Blocks.FirstBlock);
            }
            LogBox.ScrollToEnd();
        }

        private static Brush ClassifyBrush(string message)
        {
            if (message.StartsWith(">>")) return LogCommandBrush;
            string body = message.StartsWith("<< ") ? message[3..] : message;
            if (body.StartsWith("ERR") || message.Contains("失败") || message.Contains("超时")
                || message.Contains("异常") || message.Contains("无法发送"))
                return LogErrorBrush;
            if (body.StartsWith("OK") || body.StartsWith("END") || message.StartsWith("已连接"))
                return LogOkBrush;
            return message.StartsWith("<<") ? LogRecvBrush : LogInfoBrush;
        }

        private static Brush FrozenBrush(string hex)
        {
            var brush = (SolidColorBrush)new BrushConverter().ConvertFromString(hex)!;
            brush.Freeze();
            return brush;
        }

        private void Send(string command)
        {
            if (!_connected || _writer == null)
            {
                Log("未连接，无法发送");
                return;
            }
            try
            {
                Log($">> {command}");
                _writer.WriteLine(command);
            }
            catch (Exception ex)
            {
                Log($"发送失败：{ex.Message}");
                HandleConnectionLost("连接已断开");
            }
        }

        private void SetConnected(bool connected)
        {
            ConnectBtn.IsEnabled = !connected;
            DisconnectBtn.IsEnabled = connected;
            HelpBtn.IsEnabled = connected;
            SnapBtn.IsEnabled = connected;
            CtlBtn.IsEnabled = connected;
            SendBtn.IsEnabled = connected;
            HostBox.IsEnabled = !connected;
            PortBox.IsEnabled = !connected;
            DoCombo.IsEnabled = connected;
            ValueCombo.IsEnabled = connected;
            StatusText.Text = connected ? "已连接" : "未连接";
            StatusText.Foreground = (Brush)FindResource(connected ? "StatusOnlineBrush" : "TextSecondaryBrush");
            StatusDot.Fill = (Brush)FindResource(connected ? "StatusOnlineBrush" : "StatusOfflineBrush");
            StatusCapsule.Background = (Brush)FindResource(connected ? "StatusOnlineBgBrush" : "StatusOfflineBgBrush");
        }

        private void Help_Click(object sender, RoutedEventArgs e) => Send("help");

        private void Snap_Click(object sender, RoutedEventArgs e) => Send("get snap");

        private void Ctl_Click(object sender, RoutedEventArgs e)
        {
            int target = ValueCombo.SelectedIndex == 1 ? 1 : 0;
            Send($"ctl do={DoCombo.SelectedIndex} {target}");
        }

        private void Send_Click(object sender, RoutedEventArgs e) => SendInput();

        private void InputBox_KeyDown(object sender, KeyEventArgs e)
        {
            if (e.Key != Key.Enter) return;
            SendInput();
            e.Handled = true;
        }

        private void SendInput()
        {
            string command = InputBox.Text.Trim();
            if (command.Length == 0) return;
            Send(command);
            InputBox.Clear();
        }

        private void Clear_Click(object sender, RoutedEventArgs e) => LogBox.Document.Blocks.Clear();

        private void InputBox_TextChanged(object sender, TextChangedEventArgs e)
        {
            InputHint.Visibility = InputBox.Text.Length == 0 ? Visibility.Visible : Visibility.Collapsed;
        }

        private void Window_Closing(object sender, System.ComponentModel.CancelEventArgs e)
        {
            if (!_connected) return;
            _connected = false;
            _cts?.Cancel();
            try { _client?.Close(); } catch { }
        }
    }
}
