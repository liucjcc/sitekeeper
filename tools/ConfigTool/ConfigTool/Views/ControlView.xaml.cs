using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;
using ConfigTool.Services;

namespace ConfigTool.Views
{
    public partial class ControlView : UserControl
    {
        private static readonly Brush LogTimeBrush = FrozenBrush("#6A6A6A");
        private static readonly Brush LogCommandBrush = FrozenBrush("#4FC1FF");
        private static readonly Brush LogOkBrush = FrozenBrush("#6A9955");
        private static readonly Brush LogErrorBrush = FrozenBrush("#F14C4C");
        private static readonly Brush LogInfoBrush = FrozenBrush("#9DA0A4");

        private readonly ApiSession _api;
        private readonly ObservableCollection<DoCard> _doCards = new();
        private readonly List<IoCard> _diCards = new();
        private bool _busy;

        public ControlView(ApiSession api)
        {
            InitializeComponent();
            _api = api;
            DoList.ItemsSource = _doCards;
            _api.ConnectedChanged += OnConnectedChanged;
            _api.SnapReceived += OnSnapReceived;
            UpdateState(_api.IsConnected);
            if (_api.IsConnected) _ = RefreshControlAsync();
        }

        private void OnConnectedChanged(bool connected)
        {
            _ = Dispatcher.InvokeAsync(async () =>
            {
                UpdateState(connected);
                if (connected) await RefreshControlAsync();
                else
                {
                    _doCards.Clear();
                    _diCards.Clear();
                    DiList.ItemsSource = null;
                    DoEmptyText.Visibility = Visibility.Visible;
                }
            });
        }

        private void UpdateState(bool connected)
        {
            CtlInfoText.Text = connected ? "已连接，等待控制通道..." : "未连接";
        }

        private async Task RefreshControlAsync()
        {
            ControlInfo? info = await _api.FetchControlAsync();
            if (info == null || !_api.IsConnected) return;
            _doCards.Clear();
            _diCards.Clear();
            foreach (ControlChannel ch in info.Do)
            {
                _doCards.Add(new DoCard(ch.No, $"DO{ch.No} {ch.Display}".TrimEnd(),
                    ch.OnText, ch.OffText));
            }
            foreach (ControlChannel ch in info.Di)
            {
                _diCards.Add(new IoCard(ch.No, $"DI{ch.No} {ch.Display}".TrimEnd(), "-",
                    ch.OnText, ch.OffText));
            }
            bool hasControl = info.Model.Length > 0 || info.Do.Count > 0 || info.Di.Count > 0;
            if (_diCards.Count == 0 && hasControl)
            {
                for (int i = 0; i < 8; ++i) _diCards.Add(new IoCard(i, $"DI{i}", "-"));
            }
            DiList.ItemsSource = _diCards;
            DoEmptyText.Visibility = _doCards.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
            CtlInfoText.Text = $"model={info.Model} · DO {info.Do.Count} 路 · DI {info.Di.Count} 路"
                + (_doCards.Count == 0 ? "（网关未配置控制通道）" : "");
        }

        private void OnSnapReceived(SnapFrame frame)
        {
            if (!frame.HasControl) return;
            _ = Dispatcher.InvokeAsync(() =>
            {
                foreach (DoCard card in _doCards)
                {
                    if (card.No < 8) card.SetValue(frame.Do[card.No]);
                }
                foreach (IoCard card in _diCards)
                {
                    if (card.No < 8) card.SetValue(frame.Di[card.No]);
                }
            });
        }

        private void DoOn_Click(object sender, RoutedEventArgs e) => Send((int)((Button)sender).Tag, 1);

        private void DoOff_Click(object sender, RoutedEventArgs e) => Send((int)((Button)sender).Tag, 0);

        private async void Send(int doNo, int value)
        {
            if (_busy) return;
            _busy = true;
            string? receipt = await _api.SendCtlAsync(doNo, value, AppendCtlLog);
            if (receipt != null) AppendCtlLog($"<< {receipt}");
            _busy = false;
        }

        private void AppendCtlLog(string message)
        {
            if (!Dispatcher.CheckAccess())
            {
                _ = Dispatcher.InvokeAsync(() => AppendCtlLog(message));
                return;
            }
            var paragraph = new Paragraph { Margin = new Thickness(0) };
            paragraph.Inlines.Add(new Run($"{DateTime.Now:HH:mm:ss} ") { Foreground = LogTimeBrush });
            paragraph.Inlines.Add(new Run(message) { Foreground = ClassifyBrush(message) });
            CtlLogBox.Document.Blocks.Add(paragraph);
            while (CtlLogBox.Document.Blocks.Count > 500)
            {
                CtlLogBox.Document.Blocks.Remove(CtlLogBox.Document.Blocks.FirstBlock);
            }
            CtlLogBox.ScrollToEnd();
        }

        private static Brush ClassifyBrush(string message)
        {
            if (message.StartsWith(">>")) return LogCommandBrush;
            if (message.Contains("\"Status\":\"done\"") || message.Contains("成功")) return LogOkBrush;
            if (message.Contains("失败") || message.Contains("超时") || message.Contains("未连接")
                || message.Contains("\"Status\":\"error\""))
                return LogErrorBrush;
            return LogInfoBrush;
        }

        private static Brush FrozenBrush(string hex)
        {
            var brush = (SolidColorBrush)new BrushConverter().ConvertFromString(hex)!;
            brush.Freeze();
            return brush;
        }

        private void ClearLog_Click(object sender, RoutedEventArgs e) => CtlLogBox.Document.Blocks.Clear();
    }

    public sealed class DoCard : INotifyPropertyChanged
    {
        private string _stateText = "-";

        public DoCard(int no, string title, string onText = "", string offText = "")
        {
            No = no;
            Title = title;
            OnText = onText;
            OffText = offText;
        }

        public int No { get; }
        public string Title { get; }
        public string OnText { get; }
        public string OffText { get; }

        public string StateText
        {
            get => _stateText;
            set
            {
                _stateText = value;
                PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(StateText)));
            }
        }

        /// <summary>按逻辑值 1/0 设置状态文本，未配置文本时回退显示 1/0。</summary>
        public void SetValue(bool value)
        {
            StateText = value
                ? (OnText.Length > 0 ? OnText : "1")
                : (OffText.Length > 0 ? OffText : "0");
        }

        public event PropertyChangedEventHandler? PropertyChanged;
    }
}
