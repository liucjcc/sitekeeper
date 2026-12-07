using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Windows;
using System.Windows.Controls;
using ConfigTool.Services;

namespace ConfigTool.Views
{
    public partial class ControlView : UserControl
    {
        private readonly ConsoleSession _session;
        private readonly ObservableCollection<DoItem> _doItems = new();

        public ControlView(ConsoleSession session)
        {
            InitializeComponent();
            _session = session;
            for (int i = 0; i < 8; ++i)
            {
                DoCombo.Items.Add($"DO{i}");
                _doItems.Add(new DoItem($"DO{i}"));
            }
            DoCombo.SelectedIndex = 0;
            ValueCombo.Items.Add("0 断开");
            ValueCombo.Items.Add("1 闭合");
            ValueCombo.SelectedIndex = 0;
            DoList.ItemsSource = _doItems;
            _session.ConnectedChanged += OnConnectedChanged;
            _session.LineReceived += OnLineReceived;
            UpdateState(_session.IsConnected);
        }

        private void OnConnectedChanged(bool connected)
        {
            _ = Dispatcher.InvokeAsync(() => UpdateState(connected));
        }

        private void UpdateState(bool connected)
        {
            CtlBtn.IsEnabled = connected;
            DoCombo.IsEnabled = connected;
            ValueCombo.IsEnabled = connected;
            if (!connected) CtlStatusText.Text = "未连接";
        }

        private void Ctl_Click(object sender, RoutedEventArgs e)
        {
            int target = ValueCombo.SelectedIndex == 1 ? 1 : 0;
            _session.Send($"ctl do={DoCombo.SelectedIndex} {target}");
        }

        private void OnLineReceived(string line)
        {
            if (!line.StartsWith("OK done ") && !line.StartsWith("ERR done ")) return;
            int doNo = -1;
            int value = -1;
            string di = "";
            foreach (string token in line.Split(' ', StringSplitOptions.RemoveEmptyEntries))
            {
                if (token.StartsWith("do=") && int.TryParse(token.AsSpan(3), out int d)) doNo = d;
                else if (token.StartsWith("value=") && int.TryParse(token.AsSpan(6), out int v)) value = v;
                else if (token.StartsWith("di=") && int.TryParse(token.AsSpan(3), out int i)) di = i.ToString();
            }
            _ = Dispatcher.InvokeAsync(() =>
            {
                if (doNo >= 0 && doNo < _doItems.Count && value >= 0)
                {
                    _doItems[doNo].State = value == 1 ? "1" : "0";
                }
                DiText.Text = di.Length > 0 ? $"DI（DO{doNo}）：{di}" : "DI：-";
                CtlStatusText.Text = line;
            });
        }
    }

    public sealed class DoItem : INotifyPropertyChanged
    {
        private string _state = "-";

        public DoItem(string name)
        {
            Name = name;
        }

        public string Name { get; }

        public string State
        {
            get => _state;
            set
            {
                _state = value;
                PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(State)));
            }
        }

        public event PropertyChangedEventHandler? PropertyChanged;
    }
}
