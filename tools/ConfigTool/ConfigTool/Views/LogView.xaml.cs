using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Media;
using ConfigTool.Services;

namespace ConfigTool.Views
{
    public partial class LogView : UserControl
    {
        private static readonly Brush LogTimeBrush = FrozenBrush("#6A6A6A");
        private static readonly Brush LogCommandBrush = FrozenBrush("#4FC1FF");
        private static readonly Brush LogRecvBrush = FrozenBrush("#D4D4D4");
        private static readonly Brush LogOkBrush = FrozenBrush("#6A9955");
        private static readonly Brush LogErrorBrush = FrozenBrush("#F14C4C");
        private static readonly Brush LogInfoBrush = FrozenBrush("#9DA0A4");

        private readonly ConsoleSession _session;

        public LogView(ConsoleSession session)
        {
            InitializeComponent();
            _session = session;
            _session.ConnectedChanged += OnConnectedChanged;
            _session.StatsChanged += OnStatsChanged;
            UpdateState(_session.IsConnected);
            UpdateStats();
        }

        public void Append(string message)
        {
            if (!Dispatcher.CheckAccess())
            {
                _ = Dispatcher.InvokeAsync(() => Append(message));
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

        private void OnConnectedChanged(bool connected)
        {
            _ = Dispatcher.InvokeAsync(() => UpdateState(connected));
        }

        private void UpdateState(bool connected)
        {
            HelpBtn.IsEnabled = connected;
            SendBtn.IsEnabled = connected;
        }

        private void OnStatsChanged()
        {
            _ = Dispatcher.InvokeAsync(UpdateStats);
        }

        private void UpdateStats()
        {
            StatsText.Text =
                $"发送 {_session.SentCount} · 接收 {_session.LineCount} 行"
                + $" · ERR {_session.ErrCount}";
        }

        private void Help_Click(object sender, RoutedEventArgs e) => _session.Send("help");

        private void Clear_Click(object sender, RoutedEventArgs e) => LogBox.Document.Blocks.Clear();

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
            _session.Send(command);
            InputBox.Clear();
        }

        private void InputBox_TextChanged(object sender, TextChangedEventArgs e)
        {
            InputHint.Visibility = InputBox.Text.Length == 0 ? Visibility.Visible : Visibility.Collapsed;
        }
    }
}
