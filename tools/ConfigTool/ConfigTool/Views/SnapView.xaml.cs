using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Windows;
using System.Windows.Controls;
using ConfigTool.Services;

namespace ConfigTool.Views
{
    public partial class SnapView : UserControl
    {
        private const int MaxAlarmRows = 200;

        private readonly ApiSession _api;
        private readonly ObservableCollection<AlarmRow> _alarmRows = new();
        private readonly List<IoCard> _doCards = new();
        private readonly List<IoCard> _diCards = new();

        public SnapView(ApiSession api)
        {
            InitializeComponent();
            _api = api;
            _api.SnapReceived += OnSnapReceived;
            _api.AlarmReceived += OnAlarmReceived;
            _api.ConnectedChanged += OnConnectedChanged;
            AlarmGrid.ItemsSource = _alarmRows;
            BuildGenericCards();
            UpdateState(_api.IsConnected);
            if (_api.IsConnected) _ = RefreshControlAsync();
        }

        private void BuildGenericCards()
        {
            _doCards.Clear();
            _diCards.Clear();
            for (int i = 0; i < 8; ++i)
            {
                _doCards.Add(new IoCard(i, $"DO{i}", "-"));
                _diCards.Add(new IoCard(i, $"DI{i}", "-"));
            }
            DoList.ItemsSource = _doCards;
            DiList.ItemsSource = _diCards;
        }

        private void OnConnectedChanged(bool connected)
        {
            _ = Dispatcher.InvokeAsync(async () =>
            {
                UpdateState(connected);
                if (connected) await RefreshControlAsync();
                else BuildGenericCards();
            });
        }

        private async Task RefreshControlAsync()
        {
            ControlInfo? info = await _api.FetchControlAsync();
            if (info == null || !_api.IsConnected) return;
            _doCards.Clear();
            _diCards.Clear();
            foreach (ControlChannel ch in info.Do)
            {
                _doCards.Add(new IoCard(ch.No, $"DO{ch.No} {ch.Display}".TrimEnd(), "-",
                    ch.OnText, ch.OffText));
            }
            foreach (ControlChannel ch in info.Di)
            {
                _diCards.Add(new IoCard(ch.No, $"DI{ch.No} {ch.Display}".TrimEnd(), "-",
                    ch.OnText, ch.OffText));
            }
            if (_doCards.Count == 0)
            {
                for (int i = 0; i < 8; ++i) _doCards.Add(new IoCard(i, $"DO{i}", "-"));
            }
            if (_diCards.Count == 0)
            {
                for (int i = 0; i < 8; ++i) _diCards.Add(new IoCard(i, $"DI{i}", "-"));
            }
            DoList.ItemsSource = null;
            DiList.ItemsSource = null;
            DoList.ItemsSource = _doCards;
            DiList.ItemsSource = _diCards;
        }

        private void UpdateState(bool connected)
        {
            SnapStatusText.Text = connected ? "等待快照..." : "未连接";
        }

        private void OnSnapReceived(SnapFrame frame)
        {
            _ = Dispatcher.InvokeAsync(() =>
            {
                var rows = new List<SnapRow>(frame.Points.Count + frame.Computed.Count);
                foreach (SnapPoint p in frame.Points)
                {
                    rows.Add(new SnapRow(p.Id, p.Label, p.Name, p.Value, p.Unit, p.Quality, p.Ts));
                }
                foreach (SnapPoint p in frame.Computed)
                {
                    rows.Add(new SnapRow(p.Id, p.Label, p.Name, p.Value, p.Unit, p.Quality, p.Ts));
                }
                SnapGrid.ItemsSource = rows;
                SnapStatusText.Text = $"seq {frame.Seq} · {rows.Count} 点 · {DateTime.Now:HH:mm:ss}";
                UpdateMasks(frame);
            });
        }

        private void UpdateMasks(SnapFrame frame)
        {
            if (!frame.HasControl) return;
            foreach (IoCard card in _doCards)
            {
                if (card.No < 8) card.SetValue(frame.Do[card.No]);
            }
            foreach (IoCard card in _diCards)
            {
                if (card.No < 8) card.SetValue(frame.Di[card.No]);
            }
        }

        private void OnAlarmReceived(AlarmEvent ev)
        {
            _ = Dispatcher.InvokeAsync(() =>
            {
                _alarmRows.Insert(0, new AlarmRow
                {
                    Time = ev.Ts,
                    Level = ev.Level switch
                    {
                        "high" => "高",
                        "low" => "低",
                        "restore" => "恢复",
                        _ => ev.Level,
                    },
                    Label = ev.Label.Length > 0 ? ev.Label : ev.Name,
                    Value = ev.Value,
                });
                while (_alarmRows.Count > MaxAlarmRows) _alarmRows.RemoveAt(_alarmRows.Count - 1);
                AlarmCountText.Text = _alarmRows.Count.ToString();
            });
        }

        private void ClearAlarm_Click(object sender, RoutedEventArgs e)
        {
            _alarmRows.Clear();
            AlarmCountText.Text = "0";
        }
    }

    public sealed class SnapRow
    {
        public SnapRow(string id, string label, string name, string value, string unit,
            string quality, string ts)
        {
            Id = id;
            Label = label;
            Name = name;
            Value = value;
            Unit = unit;
            Quality = quality;
            Ts = ts;
        }

        public string Id { get; }
        public string Label { get; }
        public string Name { get; }
        public string Value { get; }
        public string Unit { get; }
        public string Quality { get; }
        public string Ts { get; }
    }

    public sealed class AlarmRow
    {
        public string Time { get; set; } = "";
        public string Level { get; set; } = "";
        public string Label { get; set; } = "";
        public string Value { get; set; } = "";
    }

    public sealed class IoCard : INotifyPropertyChanged
    {
        private string _stateText;

        public IoCard(int no, string title, string stateText,
                      string onText = "", string offText = "")
        {
            No = no;
            Title = title;
            _stateText = stateText;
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

        /// <summary>按值 1/0 设置状态文本，未配置文本时回退显示 1/0。</summary>
        public void SetValue(bool value)
        {
            StateText = value
                ? (OnText.Length > 0 ? OnText : "1")
                : (OffText.Length > 0 ? OffText : "0");
        }

        public event PropertyChangedEventHandler? PropertyChanged;
    }
}
