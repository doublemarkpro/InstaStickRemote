using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.IO.Ports;
using System.Linq;
using System.Management;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using System.Windows.Forms;

internal sealed class FlashPackage
{
    private static readonly string[] ImageNames = { "bootloader.bin", "partitions.bin", "boot_app0.bin", "firmware.bin" };
    private static readonly int[] Addresses = { 0x0000, 0x8000, 0xe000, 0x10000 };
    private static readonly int[] Limits = { 0x8000, 0x1000, 0x2000, 0x330000 };
    private readonly string root;

    internal FlashPackage(string root) { this.root = root; }

    internal string RuntimePath { get { return Path.Combine(root, "runtime", "esptool.exe"); } }
    internal string ImagesDirectory { get { return Path.Combine(root, "images"); } }

    internal void Verify()
    {
        string[] checksums = File.ReadAllLines(Path.Combine(root, "SHA256SUMS.txt"));
        VerifyFile(RuntimePath, "runtime/esptool.exe", checksums);
        for (int i = 0; i < ImageNames.Length; i++)
        {
            string path = Path.Combine(ImagesDirectory, ImageNames[i]);
            long size = new FileInfo(path).Length;
            if (size == 0 || size > Limits[i])
                throw new InvalidDataException(ImageNames[i] + " 超出了烧录分区大小。");
            VerifyFile(path, "images/" + ImageNames[i], checksums);
        }
    }

    private static void VerifyFile(string path, string name, string[] checksums)
    {
        string suffix = "  " + name;
        string entry = checksums.SingleOrDefault(line => line.EndsWith(suffix, StringComparison.Ordinal));
        using (var sha = SHA256.Create())
        using (var file = File.OpenRead(path))
        {
            string actual = BitConverter.ToString(sha.ComputeHash(file)).Replace("-", "");
            if (entry == null || !String.Equals(entry, actual + suffix, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException(name + " 的完整性校验失败。请重新下载并解压。");
        }
    }

    internal string WriteArguments(string port)
    {
        var args = new StringBuilder(PortArguments(port, 460800));
        args.Append(" --before no_reset --after hard_reset write_flash -z --flash_mode dio --flash_freq 80m --flash_size 8MB");
        for (int i = 0; i < ImageNames.Length; i++)
        {
            args.AppendFormat(" 0x{0:x} {1}", Addresses[i], ImageNames[i]);
        }
        return args.ToString();
    }

    internal static string ProbeArguments(string port)
    {
        return PortArguments(port, 115200) + " --before default_reset --after no_reset --no-stub flash_id";
    }

    private static string PortArguments(string port, int baud)
    {
        if (!Regex.IsMatch(port, @"\ACOM[0-9]{1,4}\z", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant))
            throw new ArgumentException("串口名称无效。");
        return "--chip esp32s3 --port " + port + " --baud " + baud;
    }

    internal static bool IsExpectedChip(string output)
    {
        return Regex.IsMatch(output, @"\bESP32-S3\b", RegexOptions.IgnoreCase) &&
            Regex.IsMatch(output, @"Detected flash size:\s*8\s*MB\b", RegexOptions.IgnoreCase);
    }
}

internal sealed class UsbPort
{
    internal readonly string Port;
    internal readonly string InstanceId;

    private UsbPort(string port, string instanceId)
    {
        Port = port;
        InstanceId = instanceId;
    }

    public override string ToString() { return Port + " · Espressif USB"; }

    internal static List<UsbPort> Find()
    {
        var ports = new List<UsbPort>();
        var present = new HashSet<string>(SerialPort.GetPortNames(), StringComparer.OrdinalIgnoreCase);
        using (var query = new ManagementObjectSearcher(
            "SELECT Name, PNPDeviceID FROM Win32_PnPEntity WHERE PNPClass='Ports' AND ConfigManagerErrorCode=0"))
        using (var results = query.Get())
        {
            foreach (ManagementBaseObject result in results)
            {
                using (result)
                {
                    string id = Convert.ToString(result["PNPDeviceID"]);
                    if (!id.StartsWith(@"USB\VID_303A&PID_1001", StringComparison.OrdinalIgnoreCase)) continue;
                    var port = Regex.Match(Convert.ToString(result["Name"]), @"\((COM[0-9]{1,4})\)\s*$", RegexOptions.IgnoreCase);
                    if (port.Success && present.Contains(port.Groups[1].Value))
                        ports.Add(new UsbPort(port.Groups[1].Value, id));
                }
            }
        }
        return ports.OrderBy(port => Int32.Parse(port.Port.Substring(3))).ToList();
    }

    internal bool Matches(UsbPort other)
    {
        return String.Equals(InstanceId, other.InstanceId, StringComparison.OrdinalIgnoreCase) &&
            String.Equals(Port, other.Port, StringComparison.OrdinalIgnoreCase);
    }
}

internal sealed class FlasherWindow : Form
{
    private readonly FlashPackage package;
    private readonly ComboBox ports = new ComboBox();
    private readonly Button refresh = new Button();
    private readonly Button flash = new Button();
    private readonly Label status = new Label();
    private readonly TextBox log = new TextBox();
    private bool busy;

    internal FlasherWindow(FlashPackage package)
    {
        this.package = package;
        Text = "InstaStickRemote · StickS3 一键烧录";
        StartPosition = FormStartPosition.CenterScreen;
        Font = new Font("Microsoft YaHei UI", 10);
        ClientSize = new Size(640, 420);
        MinimumSize = new Size(600, 400);

        var title = new Label { Text = "StickS3 一键烧录", Font = new Font(Font.FontFamily, 18, FontStyle.Bold),
            AutoSize = true, Location = new Point(22, 17) };
        var instructions = new Label { Text = "连接 StickS3 的 USB 数据线，选中它的串口后点「烧录」。\r\n固件包含 UCD2 主模式和 Mini HID 实验模式。",
            Location = new Point(24, 57), Size = new Size(590, 49) };
        ports.DropDownStyle = ComboBoxStyle.DropDownList;
        ports.SetBounds(24, 117, 247, 33);
        ports.SelectedIndexChanged += delegate { flash.Enabled = !busy && ports.SelectedItem is UsbPort; };

        refresh.Text = "刷新串口";
        refresh.SetBounds(281, 115, 104, 36);
        refresh.Click += async delegate { await RefreshPorts(); };
        flash.Text = "烧录";
        flash.SetBounds(394, 115, 111, 36);
        flash.BackColor = Color.FromArgb(16, 92, 166);
        flash.ForeColor = Color.White;
        flash.FlatStyle = FlatStyle.Flat;
        flash.Click += async delegate { await FlashSelected(); };
        flash.Enabled = false;

        status.SetBounds(24, 160, 590, 55);
        log.SetBounds(24, 221, 592, 173);
        log.Multiline = true;
        log.ReadOnly = true;
        log.ScrollBars = ScrollBars.Vertical;
        log.Font = new Font("Consolas", 9);
        log.Anchor = AnchorStyles.Top | AnchorStyles.Bottom | AnchorStyles.Left | AnchorStyles.Right;
        Controls.AddRange(new Control[] { title, instructions, ports, refresh, flash, status, log });
        Shown += async delegate { await RefreshPorts(); };
        FormClosing += delegate(object sender, FormClosingEventArgs e) { if (busy) e.Cancel = true; };
    }

    private void SetBusy(bool value)
    {
        busy = value;
        ports.Enabled = refresh.Enabled = !value;
        flash.Enabled = !value && ports.SelectedItem is UsbPort;
    }

    private async Task RefreshPorts()
    {
        SetBusy(true);
        status.Text = "正在查找 StickS3 串口…";
        try
        {
            List<UsbPort> found = await Task.Run(() => UsbPort.Find());
            ports.Items.Clear();
            ports.Items.AddRange(found.Cast<object>().ToArray());
            if (found.Count == 1) ports.SelectedIndex = 0;
            status.Text = found.Count == 0
                ? "未发现 Espressif USB 串口。请用数据线连接，必要时长按 Stick 电源键至绿灯闪烁后松开，再刷新。"
                : found.Count == 1 ? "串口已选中。请确认接的是 StickS3，再点「烧录」。"
                                   : "检测到多个 Espressif 设备，请选中 StickS3 的串口。";
        }
        catch (Exception error)
        {
            ports.Items.Clear();
            status.Text = "无法读取串口列表。请检查 Windows 设备管理器。";
            log.AppendText(error.Message + Environment.NewLine);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private async Task FlashSelected()
    {
        var port = ports.SelectedItem as UsbPort;
        if (port == null) return;
        SetBusy(true);
        log.Clear();
        status.Text = "正在检查烧录包和设备。请保持 USB 连接。";
        try
        {
            await Task.Run(() =>
            {
                package.Verify();
                if (!UsbPort.Find().Any(device => device.Matches(port)))
                    throw new IOException("所选设备已断开或串口已变更，请刷新。");
                Report("已校验烧录包。正在识别芯片和闪存容量。");
                string probe = RunEsptool(FlashPackage.ProbeArguments(port.Port));
                if (!FlashPackage.IsExpectedChip(probe))
                    throw new InvalidDataException("目标需为 ESP32-S3 / 8 MB，当前设备未通过识别。");
                Report("已识别 ESP32-S3 / 8 MB。开始写入并验证。");
                RunEsptool(package.WriteArguments(port.Port));
            });
            status.Text = "烧录与校验完成。若屏幕未自动亮起，短按一次 Stick 电源键重启。";
        }
        catch (Exception error)
        {
            log.AppendText(error.Message + Environment.NewLine);
            status.Text = "未完成烧录。请参考下方日志，检查数据线和串口占用后重试。";
        }
        finally
        {
            SetBusy(false);
        }
    }

    private void Report(string line)
    {
        BeginInvoke(new Action(() => log.AppendText(line + Environment.NewLine)));
    }

    private string RunEsptool(string args)
    {
        var output = new StringBuilder();
        using (var process = new Process())
        {
            process.StartInfo = new ProcessStartInfo(package.RuntimePath, args) {
                WorkingDirectory = package.ImagesDirectory, CreateNoWindow = true, UseShellExecute = false,
                RedirectStandardOutput = true, RedirectStandardError = true
            };
            DataReceivedEventHandler capture = delegate(object sender, DataReceivedEventArgs e)
            {
                if (e.Data == null) return;
                lock (output) output.AppendLine(e.Data);
                Report(e.Data);
            };
            process.OutputDataReceived += capture;
            process.ErrorDataReceived += capture;
            process.Start();
            process.BeginOutputReadLine();
            process.BeginErrorReadLine();
            process.WaitForExit();
            if (process.ExitCode != 0)
                throw new IOException("esptool 退出码 " + process.ExitCode + "。");
        }
        return output.ToString();
    }
}

internal static class Program
{
    [STAThread]
    private static int Main(string[] args)
    {
        var package = new FlashPackage(AppDomain.CurrentDomain.BaseDirectory);
        if (args.Length != 0)
        {
            try
            {
                switch (args[0])
                {
                    case "--check":
                        package.Verify();
                        Console.WriteLine("Package verified.");
                        return 0;
                    case "--ports":
                        foreach (UsbPort port in UsbPort.Find()) Console.WriteLine(port.Port);
                        return 0;
                    default:
                        return 2;
                }
            }
            catch (Exception error)
            {
                Console.Error.WriteLine(error.Message);
                return 1;
            }
        }
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        Application.Run(new FlasherWindow(package));
        return 0;
    }
}
