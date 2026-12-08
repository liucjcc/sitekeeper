using System.Diagnostics;
using System.IO;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;
using ConfigTool.Services;
using Microsoft.Win32;

namespace ConfigTool.Views
{
    public partial class ConfigView : UserControl
    {
        private static readonly Brush LogTimeBrush = FrozenBrush("#6A6A6A");
        private static readonly Brush LogCommandBrush = FrozenBrush("#4FC1FF");
        private static readonly Brush LogOkBrush = FrozenBrush("#6A9955");
        private static readonly Brush LogErrorBrush = FrozenBrush("#F14C4C");
        private static readonly Brush LogInfoBrush = FrozenBrush("#9DA0A4");
        private static readonly string ConfigFilePath =
            Path.Combine(AppContext.BaseDirectory, "modbus_config.json");

        private readonly ApiSession _api;
        private bool _busy;

        public ConfigView(ApiSession api)
        {
            InitializeComponent();
            _api = api;
            _api.ConnectedChanged += OnConnectedChanged;
            UpdateState(_api.IsConnected);
            AppendLog("配置文件：" + ConfigFilePath);
        }

        private void OnConnectedChanged(bool connected)
        {
            _ = Dispatcher.InvokeAsync(() =>
            {
                if (!connected) _busy = false;
                UpdateState(connected);
            });
        }

        private void UpdateState(bool connected)
        {
            ConfigDownloadBtn.IsEnabled = connected && !_busy;
            ConfigUploadBtn.IsEnabled = connected && !_busy;
        }

        private void AppendLog(string message)
        {
            if (!Dispatcher.CheckAccess())
            {
                _ = Dispatcher.InvokeAsync(() => AppendLog(message));
                return;
            }
            var paragraph = new Paragraph { Margin = new Thickness(0) };
            paragraph.Inlines.Add(new Run($"{DateTime.Now:HH:mm:ss} ") { Foreground = LogTimeBrush });
            paragraph.Inlines.Add(new Run(message) { Foreground = ClassifyBrush(message) });
            CfgLogBox.Document.Blocks.Add(paragraph);
            while (CfgLogBox.Document.Blocks.Count > 500)
            {
                CfgLogBox.Document.Blocks.Remove(CfgLogBox.Document.Blocks.FirstBlock);
            }
            CfgLogBox.ScrollToEnd();
        }

        private static Brush ClassifyBrush(string message)
        {
            if (message.StartsWith(">>")) return LogCommandBrush;
            if (message.Contains("成功") || message.Contains("通过")) return LogOkBrush;
            if (message.Contains("失败") || message.Contains("错误") || message.Contains("超时")
                || message.Contains("未连接") || message.Contains("无法"))
                return LogErrorBrush;
            return LogInfoBrush;
        }

        private static Brush FrozenBrush(string hex)
        {
            var brush = (SolidColorBrush)new BrushConverter().ConvertFromString(hex)!;
            brush.Freeze();
            return brush;
        }

        private void ClearLog_Click(object sender, RoutedEventArgs e) => CfgLogBox.Document.Blocks.Clear();

        private async Task DownloadAsync()
        {
            if (!_api.IsConnected || _busy) return;
            if (File.Exists(ConfigFilePath))
            {
                MessageBoxResult result = MessageBox.Show(
                    $"本地配置已存在：\n{ConfigFilePath}\n\n是否覆盖？",
                    "下载配置", MessageBoxButton.YesNo, MessageBoxImage.Question);
                if (result != MessageBoxResult.Yes)
                {
                    AppendLog("已取消下载（保留本地文件）");
                    return;
                }
            }
            _busy = true;
            UpdateState(true);
            byte[]? bytes = await _api.DownloadConfigAsync(AppendLog);
            _busy = false;
            UpdateState(_api.IsConnected);
            if (bytes == null) return;
            try
            {
                File.WriteAllBytes(ConfigFilePath, bytes);
                AppendLog($"已保存 {bytes.Length} 字节 → {ConfigFilePath}");
            }
            catch (Exception ex)
            {
                AppendLog("下载成功但保存失败：" + ex.Message);
            }
        }

        private void ConfigDownload_Click(object sender, RoutedEventArgs e) => _ = DownloadAsync();

        private void ConfigEdit_Click(object sender, RoutedEventArgs e)
        {
            if (!File.Exists(ConfigFilePath))
            {
                AppendLog("文件不存在，请先下载");
                return;
            }
            string? editor = FindNotepadPlusPlus();
            if (editor == null)
            {
                AppendLog("未检测到 Notepad++，请先安装");
                MessageBox.Show("未检测到 Notepad++，请先安装后再编辑。", "提示");
                return;
            }
            try
            {
                Process.Start(new ProcessStartInfo
                {
                    FileName = editor,
                    Arguments = "\"" + ConfigFilePath + "\"",
                    UseShellExecute = true,
                });
                AppendLog("已用 Notepad++ 打开配置");
            }
            catch (Exception ex)
            {
                AppendLog("启动 Notepad++ 失败：" + ex.Message);
                MessageBox.Show("启动 Notepad++ 失败：" + ex.Message, "提示");
            }
        }

        private static string? FindNotepadPlusPlus()
        {
            foreach (RegistryView view in new[] { RegistryView.Registry64, RegistryView.Registry32 })
            {
                foreach (RegistryHive root in new[] { RegistryHive.LocalMachine, RegistryHive.CurrentUser })
                {
                    try
                    {
                        using RegistryKey baseKey = RegistryKey.OpenBaseKey(root, view);
                        using RegistryKey? key = baseKey.OpenSubKey(@"SOFTWARE\Notepad++");
                        if (key?.GetValue("Install_Dir") is string dir)
                        {
                            string exe = Path.Combine(dir, "notepad++.exe");
                            if (File.Exists(exe)) return exe;
                        }
                    }
                    catch
                    {
                    }
                }
            }
            string[] candidates =
            {
                Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),
                    "Notepad++", "notepad++.exe"),
                Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86),
                    "Notepad++", "notepad++.exe"),
            };
            foreach (string exe in candidates)
            {
                if (File.Exists(exe)) return exe;
            }
            return null;
        }

        private void ConfigValidate_Click(object sender, RoutedEventArgs e)
        {
            if (!File.Exists(ConfigFilePath))
            {
                AppendLog("文件不存在，请先下载");
                return;
            }
            string json;
            try
            {
                json = File.ReadAllText(ConfigFilePath);
            }
            catch (IOException ex)
            {
                AppendLog("读取文件失败：" + ex.Message);
                return;
            }
            try
            {
                using JsonDocument document = JsonDocument.Parse(json);
            }
            catch (JsonException ex)
            {
                AppendLog("验证失败：JSON 格式错误");
                MessageBox.Show("JSON 格式错误：\n" + ex.Message, "提示");
                return;
            }
            AppendLog("验证通过：JSON 格式正确（网关上传时还会做完整配置校验）");
        }

        private async void ConfigUpload_Click(object sender, RoutedEventArgs e)
        {
            if (!_api.IsConnected || _busy) return;
            if (!File.Exists(ConfigFilePath))
            {
                AppendLog("文件不存在，请先下载");
                return;
            }
            string json;
            try
            {
                json = File.ReadAllText(ConfigFilePath);
            }
            catch (IOException ex)
            {
                AppendLog("读取文件失败，未上传");
                MessageBox.Show("读取文件失败：\n" + ex.Message, "提示");
                return;
            }
            try
            {
                using JsonDocument document = JsonDocument.Parse(json);
            }
            catch (JsonException ex)
            {
                AppendLog("JSON 格式错误，未上传");
                MessageBox.Show("JSON 格式错误，未上传：\n" + ex.Message, "提示");
                return;
            }

            _busy = true;
            UpdateState(true);
            string? receipt = await _api.UploadConfigAsync(json, AppendLog);
            _busy = false;
            UpdateState(_api.IsConnected);
            if (receipt == null) return;
            if (receipt.StartsWith("200"))
            {
                AppendLog("保存成功：" + receipt + "（网关重启后生效）");
            }
            else
            {
                AppendLog("上传失败：" + receipt);
                MessageBox.Show(receipt, "上传失败");
            }
        }
    }
}
