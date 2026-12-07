using System.Diagnostics;
using System.IO;
using System.Text;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using ConfigTool.Services;
using Microsoft.Win32;

namespace ConfigTool.Views
{
    public partial class ConfigView : UserControl
    {
        private static readonly string ConfigFilePath =
            Path.Combine(AppContext.BaseDirectory, "modbus_config.json");

        private readonly ConsoleSession _session;
        private bool _downloading;

        public ConfigView(ConsoleSession session)
        {
            InitializeComponent();
            _session = session;
            ConfigPathText.Text = "配置文件：" + ConfigFilePath;
            _session.ConnectedChanged += OnConnectedChanged;
            _session.LineReceived += OnLineReceived;
            _session.ConfigDownloadCompleted += OnConfigDownloadCompleted;
            UpdateState(_session.IsConnected);
        }

        private void OnConnectedChanged(bool connected)
        {
            _ = Dispatcher.InvokeAsync(() => UpdateState(connected));
        }

        private void UpdateState(bool connected)
        {
            ConfigDownloadBtn.IsEnabled = connected;
            ConfigUploadBtn.IsEnabled = connected;
            if (!connected) _downloading = false;
        }

        private void OnConfigDownloadCompleted(byte[] bytes)
        {
            _downloading = false;
            _ = Dispatcher.InvokeAsync(() =>
            {
                try
                {
                    File.WriteAllBytes(ConfigFilePath, bytes);
                    SetConfigStatus($"已下载 {bytes.Length} 字节 → {ConfigFilePath}");
                }
                catch (Exception ex)
                {
                    SetConfigStatus("下载成功但保存失败：" + ex.Message);
                }
            });
        }

        private void OnLineReceived(string line)
        {
            const string configPrefix = "OK config ";
            if (line.StartsWith(configPrefix)
                && int.TryParse(line.AsSpan(configPrefix.Length), out int size) && size > 0)
            {
                SetConfigStatus($"下载中：{size} 字节...");
                return;
            }
            if (_downloading && line.StartsWith("ERR"))
            {
                _downloading = false;
                SetConfigStatus("下载失败，见应答日志");
                return;
            }
            if (line.StartsWith("OK saved"))
            {
                SetConfigStatus(line + "（网关重启后生效）");
            }
        }

        private void SetConfigStatus(string text)
        {
            if (!Dispatcher.CheckAccess())
            {
                _ = Dispatcher.InvokeAsync(() => ConfigStatusText.Text = text);
                return;
            }
            ConfigStatusText.Text = text;
        }

        private void ConfigDownload_Click(object sender, RoutedEventArgs e)
        {
            if (!_session.IsConnected || _session.IsTransferring) return;
            if (_session.Send("get config"))
            {
                _downloading = true;
                SetConfigStatus("请求配置中...");
            }
        }

        private void ConfigEdit_Click(object sender, RoutedEventArgs e)
        {
            if (!File.Exists(ConfigFilePath))
            {
                SetConfigStatus("文件不存在，请先下载");
                return;
            }
            string? editor = FindNotepadPlusPlus();
            if (editor == null)
            {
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
                SetConfigStatus("已用 Notepad++ 打开配置");
            }
            catch (Exception ex)
            {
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
                SetConfigStatus("文件不存在，请先下载");
                return;
            }
            string json;
            try
            {
                json = File.ReadAllText(ConfigFilePath);
            }
            catch (IOException ex)
            {
                SetConfigStatus("读取文件失败：" + ex.Message);
                return;
            }
            try
            {
                using JsonDocument document = JsonDocument.Parse(json);
            }
            catch (JsonException ex)
            {
                SetConfigStatus("验证失败：JSON 格式错误");
                MessageBox.Show("JSON 格式错误：\n" + ex.Message, "提示");
                return;
            }
            SetConfigStatus("验证通过：JSON 格式正确");
        }

        private void ConfigUpload_Click(object sender, RoutedEventArgs e)
        {
            if (!_session.IsConnected || _session.IsTransferring) return;
            if (!File.Exists(ConfigFilePath))
            {
                SetConfigStatus("文件不存在，请先下载");
                return;
            }
            string json;
            try
            {
                json = File.ReadAllText(ConfigFilePath);
            }
            catch (IOException ex)
            {
                SetConfigStatus("读取文件失败，未上传");
                MessageBox.Show("读取文件失败：\n" + ex.Message, "提示");
                return;
            }
            try
            {
                using JsonDocument document = JsonDocument.Parse(json);
            }
            catch (JsonException ex)
            {
                SetConfigStatus("JSON 格式错误，未上传");
                MessageBox.Show("JSON 格式错误，未上传：\n" + ex.Message, "提示");
                return;
            }
            byte[] payload = new UTF8Encoding(false).GetBytes(json);
            if (_session.SendConfig(payload))
            {
                SetConfigStatus("已上传，等待网关校验...");
            }
        }
    }
}
