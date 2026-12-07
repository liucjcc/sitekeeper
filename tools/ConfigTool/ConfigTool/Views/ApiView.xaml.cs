using System.Collections.ObjectModel;
using System.Windows;
using System.Windows.Controls;
using ConfigTool.Services;

namespace ConfigTool.Views
{
    public partial class ApiView : UserControl
    {
        private const int ApiPort = 9100;

        private readonly ApiSession _api = new();
        private readonly ObservableCollection<AlarmRow> _alarms = new();
        private readonly ConsoleSession _session;
        private bool _connecting;

        public ApiView(ConsoleSession session)
        {
            InitializeComponent();
            _session = session;
            for (int i = 0; i < 8; ++i) DoCombo.Items.Add($"DO{i}");
            ValueCombo.Items.Add("1 开");
            ValueCombo.Items.Add("0 关");
            DoCombo.SelectedIndex = 0;
            ValueCombo.SelectedIndex = 0;
            AlarmGrid.ItemsSource = _alarms;
            _session.ConnectedChanged += OnConsoleChanged;
            _api.ConnectedChanged += connected => _ = Dispatcher.InvokeAsync(() => UpdateState(connected));
            _api.SnapReceived += OnSnap;
            _api.AlarmReceived += OnAlarm;
            _api.Notice += message => _ = Dispatcher.InvokeAsync(() => AppendReceipt(message));
            UpdateState(false);
            if (_session.IsConnected) _ = ConnectApiAsync();
        }

        private void OnConsoleChanged(bool connected)
        {
            _ = Dispatcher.InvokeAsync(async () =>
            {
                if (connected) await ConnectApiAsync();
                else if (_api.IsConnected) _api.Disconnect("控制台连接已断开");
            });
        }

        private async Task ConnectApiAsync()
        {
            if (_api.IsConnected || _connecting || !_session.IsConnected) return;
            _connecting = true;
            try
            {
                string host = _session.ConnectedHost;
                AppendReceipt($"正在接入 API http://{host}:{ApiPort} ...");
                string? error = await _api.ConnectAsync(host, ApiPort);
                if (error != null)
                {
                    AppendReceipt(error);
                    UpdateState(false);
                    return;
                }
                ApiServerInfo info = _api.ServerInfo;
                AppendReceipt($"API 已连接 {info.Service} v{info.Version} · {info.Points} 点 · "
                              + $"控制{(info.Control ? "可用" : "未运行")} · SSE 推送中");
                ControlInfo? control = await _api.FetchControlAsync();
                FillDoCombo(control);
            }
            finally
            {
                _connecting = false;
            }
        }

        private void FillDoCombo(ControlInfo? control)
        {
            int keep = Math.Max(0, DoCombo.SelectedIndex);
            DoCombo.Items.Clear();
            for (int i = 0; i < 8; ++i)
            {
                string text = $"DO{i}";
                ControlChannel? channel = control?.Do.FirstOrDefault(c => c.No == i);
                if (channel != null && channel.Display.Length > 0) text += " " + channel.Display;
                DoCombo.Items.Add(text);
            }
            DoCombo.SelectedIndex = Math.Min(keep, DoCombo.Items.Count - 1);
        }

        private async void SendCtl_Click(object sender, RoutedEventArgs e)
        {
            if (!_api.IsConnected) return;
            SendCtlBtn.IsEnabled = false;
            try
            {
                int doNo = Math.Max(0, DoCombo.SelectedIndex);
                int value = ValueCombo.SelectedIndex == 0 ? 1 : 0;
                string? result = await _api.SendCtlAsync(doNo, value);
                if (result != null) AppendReceipt("← " + result);
            }
            finally
            {
                SendCtlBtn.IsEnabled = _api.IsConnected;
            }
        }

        private void ClearAlarm_Click(object sender, RoutedEventArgs e)
        {
            _alarms.Clear();
            AlarmCountText.Text = "共 0 条";
        }

        private void OnSnap(SnapFrame frame)
        {
            _ = Dispatcher.InvokeAsync(() =>
            {
                var rows = new List<ApiSnapRow>(frame.Points.Count + frame.Computed.Count);
                foreach (SnapPoint point in frame.Points) rows.Add(ApiSnapRow.From(point, "点位"));
                foreach (SnapPoint point in frame.Computed) rows.Add(ApiSnapRow.From(point, "计算"));
                SnapGrid.ItemsSource = rows;
                string control = frame.HasControl
                    ? $" · DO=0x{frame.DoMask:X2} DI=0x{frame.DiMask:X2}"
                    : " · 控制未运行";
                SnapStatusText.Text =
                    $"共 {rows.Count} 点 · seq {frame.Seq} · {DateTime.Now:HH:mm:ss}{control}";
            });
        }

        private void OnAlarm(AlarmEvent alarm)
        {
            _ = Dispatcher.InvokeAsync(() =>
            {
                var row = AlarmRow.From(alarm);
                _alarms.Insert(0, row);
                while (_alarms.Count > 100) _alarms.RemoveAt(_alarms.Count - 1);
                AlarmCountText.Text = $"共 {_alarms.Count} 条";
                AppendReceipt($"← alarm {row.LevelText} {row.Name} = {row.ValueText}");
            });
        }

        private void AppendReceipt(string message)
        {
            ReceiptBox.AppendText($"[{DateTime.Now:HH:mm:ss}] {message}\r\n");
            string text = ReceiptBox.Text;
            if (text.Length > 20000) ReceiptBox.Text = text.Substring(text.Length - 10000);
            ReceiptBox.ScrollToEnd();
        }

        private void UpdateState(bool connected)
        {
            SendCtlBtn.IsEnabled = connected;
            ApiStatusText.Text = connected ? "已连接（SSE 推送中）" : "未连接（随 TCP 连接自动接入）";
            if (!connected) SnapStatusText.Text = "未连接";
        }
    }

    public sealed class ApiSnapRow
    {
        public string Id { get; set; } = "";
        public string Label { get; set; } = "";
        public string Name { get; set; } = "";
        public string Value { get; set; } = "";
        public string Unit { get; set; } = "";
        public string Quality { get; set; } = "";
        public string Kind { get; set; } = "";
        public string Ts { get; set; } = "";

        public static ApiSnapRow From(SnapPoint point, string kind)
        {
            return new ApiSnapRow
            {
                Id = point.Id,
                Label = point.Label.Length > 0 ? point.Label : point.Name,
                Name = point.Name,
                Value = point.Value,
                Unit = point.Unit,
                Quality = point.Quality,
                Kind = kind,
                Ts = point.Ts,
            };
        }
    }

    public sealed class AlarmRow
    {
        public string TimeText { get; set; } = "";
        public string LevelText { get; set; } = "";
        public string Name { get; set; } = "";
        public string ValueText { get; set; } = "";

        public static AlarmRow From(AlarmEvent alarm)
        {
            return new AlarmRow
            {
                TimeText = alarm.Ts,
                LevelText = alarm.Level switch
                {
                    "high" => "高",
                    "low" => "低",
                    _ => "恢复",
                },
                Name = alarm.Label.Length > 0 ? alarm.Label : alarm.Name,
                ValueText = alarm.Value,
            };
        }
    }
}
