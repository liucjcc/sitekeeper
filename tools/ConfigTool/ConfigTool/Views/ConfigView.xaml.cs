using System.Diagnostics;
using System.IO;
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

        private readonly ApiSession _api;
        private bool _busy;

        public ConfigView(ApiSession api)
        {
            InitializeComponent();
            _api = api;
            ConfigPathText.Text = "配置文件：" + ConfigFilePath;
            _api.ConnectedChanged += OnConnectedChanged;
            UpdateState(_api.IsConnected);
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

        private void SetConfigStatus(string text)
        {
            if (!Dispatcher.CheckAccess())
            {
                _ = Dispatcher.InvokeAsync(() => ConfigStatusText.Text = text);
                return;
            }
            ConfigStatusText.Text = text;
        }

        private async void ConfigDownload_Click(object sender, RoutedEventArgs e)
        {
            if (!_api.IsConnected || _busy) return;
            _busy = true;
            UpdateState(true);
            SetConfigStatus("下载中...");
            byte[]? bytes = await _api.DownloadConfigAsync();
            _busy = false;
            UpdateState(_api.IsConnected);
            if (bytes == null)
            {
                SetConfigStatus("下载失败，见底部状态");
                return;
            }
            try
            {
                File.WriteAllBytes(ConfigFilePath, bytes);
                SetConfigStatus($"已下载 {bytes.Length} 字节 → {ConfigFilePath}");
            }
            catch (Exception ex)
            {
                SetConfigStatus("下载成功但保存失败：" + ex.Message);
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
            SetConfigStatus("验证通过：JSON 格式正确（网关上传时还会做完整配置校验）");
        }

        private async void ConfigUpload_Click(object sender, RoutedEventArgs e)
        {
            if (!_api.IsConnected || _busy) return;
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

            _busy = true;
            UpdateState(true);
            SetConfigStatus("已上传，等待网关校验...");
            string? receipt = await _api.UploadConfigAsync(json);
            _busy = false;
            UpdateState(_api.IsConnected);
            if (receipt == null)
            {
                SetConfigStatus("上传失败，见底部状态");
                return;
            }
            if (receipt.StartsWith("200"))
            {
                SetConfigStatus("保存成功：" + receipt + "（网关重启后生效）");
            }
            else
            {
                SetConfigStatus("上传失败：" + receipt);
                MessageBox.Show(receipt, "上传失败");
            }
        }
    }
}
