// Tray app: watches a USB device (UGREEN switch -> keyboard) and switches the LG UltraFine input.
// Build: build-tray.ps1  (uses .NET Framework csc, no SDK needed)
using System;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Management;
using System.Threading;
using System.Windows.Forms;

static class Program
{
    const string Vidpid = "VID_05AC&PID_024F";
    static string dir = AppDomain.CurrentDomain.BaseDirectory;
    static string logPath = Path.Combine(dir, "UltraFineSwitch.log");
    static string exe = Path.Combine(dir, "writeValueToDisplay.exe");
    static bool last;
    static bool busy;

    static void Log(string m)
    {
        try { File.AppendAllText(logPath, DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss ") + m + "\r\n"); } catch { }
    }

    static bool Present()
    {
        // Any PnP entity with this VID/PID that is not a child interface (MI_xx).
        using (var s = new ManagementObjectSearcher(
            "SELECT PNPDeviceID FROM Win32_PnPEntity WHERE PNPDeviceID LIKE 'USB\\\\" + Vidpid + "%'"))
        using (var c = s.Get())
        {
            foreach (ManagementBaseObject o in c)
            {
                string id = (string)o["PNPDeviceID"];
                if (id != null && id.IndexOf("MI_", StringComparison.OrdinalIgnoreCase) < 0) return true;
            }
        }
        return false;
    }

    static void Send(string value)
    {
        try
        {
            var psi = new ProcessStartInfo(exe, "1 " + value + " 0xF4 0x50")
            {
                CreateNoWindow = true,
                UseShellExecute = false,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                WorkingDirectory = dir
            };
            using (var p = Process.Start(psi))
            {
                string o = p.StandardOutput.ReadToEnd() + p.StandardError.ReadToEnd();
                p.WaitForExit(10000);
                Log("writeValueToDisplay " + value + " exit=" + (p.HasExited ? p.ExitCode.ToString() : "timeout") + " " + o.Trim());
            }
        }
        catch (Exception e) { Log("Send failed: " + e.Message); }
    }

    [STAThread]
    static void Main()
    {
        bool created;
        using (var mutex = new Mutex(true, "Local\\UltraFineUsbWatch_Mutex", out created))
        {
            if (!created) return;
            Application.EnableVisualStyles();

            if (!File.Exists(exe)) { MessageBox.Show("writeValueToDisplay.exe not found next to this program:\n" + exe); return; }

            try { last = Present(); } catch (Exception e) { Log("Initial check failed: " + e.Message); }
            Log("Started. Device present=" + last);

            var tray = new NotifyIcon();
            try { tray.Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch { tray.Icon = SystemIcons.Application; }
            tray.Text = "UltraFine USB Auto-Switch (Running)";
            var menu = new ContextMenuStrip();
            menu.Items.Add("Switch UltraFine to PC (HDMI 1)", null, (s, e) => ThreadPool.QueueUserWorkItem(_ => Send("0x90")));
            menu.Items.Add("Switch UltraFine to Laptop (HDMI 2)", null, (s, e) => ThreadPool.QueueUserWorkItem(_ => Send("0x91")));
            menu.Items.Add("Open log", null, (s, e) => { try { Process.Start("notepad.exe", logPath); } catch { } });
            menu.Items.Add("-");
            menu.Items.Add("Exit", null, (s, e) => { tray.Visible = false; Application.Exit(); });
            tray.ContextMenuStrip = menu;
            tray.Visible = true;

            var timer = new System.Windows.Forms.Timer { Interval = 1000 };
            timer.Tick += (s, e) =>
            {
                if (busy) return;
                busy = true;
                ThreadPool.QueueUserWorkItem(_ =>
                {
                    try
                    {
                        bool now = Present();
                        if (now != last)
                        {
                            last = now;
                            Log(now ? "USB connected -> HDMI 1 (PC)" : "USB disconnected -> HDMI 2 (Laptop)");
                            Send(now ? "0x90" : "0x91");
                        }
                    }
                    catch (Exception ex) { Log("Poll failed: " + ex.Message); }
                    finally { busy = false; }
                });
            };
            timer.Start();
            Application.Run();
            tray.Dispose();
        }
    }
}
