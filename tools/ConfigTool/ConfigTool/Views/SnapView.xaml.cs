using System.Windows.Controls;
using System.Windows.Threading;
using ConfigTool.Services;

namespace ConfigTool.Views
{
    public partial class SnapView : UserControl
    {
        private readonly ConsoleSession _session;
        private readonly DispatcherTimer _timer;

        public SnapView(ConsoleSession session)
        {
            InitializeComponent();
            _session = session;
            _timer = new DispatcherTimer();
            _timer.Tick += (_, _) => _session.RequestSnap();
            _session.SnapReceived += OnSnapReceived;
            _session.ConnectedChanged += OnConnectedChanged;
            IntervalCombo.Items.Add("关闭");
            IntervalCombo.Items.Add("1 秒");
            IntervalCombo.Items.Add("2 秒");
            IntervalCombo.Items.Add("5 秒");
            IntervalCombo.SelectedIndex = 2;
        }

        private void IntervalCombo_SelectionChanged(object sender, SelectionChangedEventArgs e)
        {
            UpdateState();
        }

        private void Refresh_Click(object sender, System.Windows.RoutedEventArgs e)
        {
            _session.RequestSnap();
        }

        private void OnConnectedChanged(bool connected)
        {
            _ = Dispatcher.InvokeAsync(UpdateState);
        }

        private void UpdateState()
        {
            bool connected = _session.IsConnected;
            RefreshBtn.IsEnabled = connected;
            double seconds = IntervalCombo.SelectedIndex switch
            {
                1 => 1,
                2 => 2,
                3 => 5,
                _ => 0,
            };
            _timer.Stop();
            if (connected && seconds > 0)
            {
                _timer.Interval = TimeSpan.FromSeconds(seconds);
                _timer.Start();
            }
            SnapStatusText.Text = connected
                ? $"已连接，{(seconds > 0 ? $"{seconds:0} 秒轮询" : "手动刷新")}"
                : "未连接";
        }

        private void OnSnapReceived(IReadOnlyList<string> lines)
        {
            _ = Dispatcher.InvokeAsync(() =>
            {
                var rows = new List<SnapRow>();
                foreach (string line in lines)
                {
                    if (line == "END") continue;
                    string[] parts = line.Split(new[] { ' ' }, 8, StringSplitOptions.RemoveEmptyEntries);
                    if (parts.Length < 8) continue;
                    rows.Add(new SnapRow
                    {
                        Id = parts[0],
                        Name = parts[1],
                        Value = parts[2],
                        Unit = parts[3],
                        Port = parts[4],
                        Channel = parts[5],
                        Ts = parts[6],
                        Label = parts[7],
                    });
                }
                SnapGrid.ItemsSource = rows;
                SnapStatusText.Text = $"共 {rows.Count} 点 · {DateTime.Now:HH:mm:ss}";
            });
        }
    }

    public sealed class SnapRow
    {
        public string Id { get; set; } = "";
        public string Name { get; set; } = "";
        public string Value { get; set; } = "";
        public string Unit { get; set; } = "";
        public string Port { get; set; } = "";
        public string Channel { get; set; } = "";
        public string Ts { get; set; } = "";
        public string Label { get; set; } = "";
    }
}
