using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using ConfigTool.Services;
using ConfigTool.Views;

namespace ConfigTool
{
    public partial class LogWindow : Window
    {
        private static readonly Color BackColor = Color.FromRgb(0x1E, 0x1E, 0x1E);

        private readonly LogView _logView;
        private bool _allowClose;

        public LogWindow(ConsoleSession session)
        {
            InitializeComponent();
            _logView = new LogView(session);
            LogHost.Children.Add(_logView);
            new WindowInteropHelper(this).EnsureHandle();
        }

        public void Append(string message) => _logView.Append(message);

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

        private void CenterOnOwner()
        {
            Window? owner = Owner;
            if (owner == null || owner.WindowState == WindowState.Minimized) return;
            Left = owner.Left + (owner.ActualWidth - Width) / 2;
            Top = owner.Top + (owner.ActualHeight - Height) / 2;
        }

        public void CloseForApp()
        {
            _allowClose = true;
            Close();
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

        protected override void OnClosing(CancelEventArgs e)
        {
            if (!_allowClose)
            {
                e.Cancel = true;
                Hide();
            }
            base.OnClosing(e);
        }
    }
}
