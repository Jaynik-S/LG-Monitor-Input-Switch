// Tray app: watches a USB device (UGREEN switch -> keyboard) and switches both LG monitors.
//   Keyboard connected    (desktop active) : UltraGear -> DisplayPort, UltraFine -> HDMI 1
//   Keyboard disconnected (laptop active)  : UltraGear -> HDMI 2,      UltraFine -> HDMI 2
// Build: build-tray.ps1  (uses .NET Framework csc, no SDK needed). Documentation: docs/
using System;
using System.Collections.Concurrent;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Management;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32;

static class Program
{
    // ---- configuration -------------------------------------------------------------------
    const string KeyboardVidPid = "VID_05AC&PID_024F";   // device that follows the UGREEN switch
    const string UltraFineSerial = "505NTEPJD716";        // EDID serial of the LG UltraFine
    const int UltraFineFallbackIndex = 1;                 // only used if no display exposes an EDID
    const string DesktopUltraGear = "0x00D0";             // DisplayPort
    const string DesktopUltraFine = "0x0090";             // HDMI 1
    const string LaptopUltraGear = "0x0091";              // HDMI 2
    const string LaptopUltraFine = "0x0091";              // HDMI 2
    const string VendorInputCode = "0xF4";
    const string SourceByte = "0x50";

    const int DebounceMs = 500;           // quiet period after a USB event before reading the state
    const int ResumeDelayMs = 3000;       // let devices re-enumerate after sleep
    const int SafetyPollMs = 15000;       // reconciliation only; device events are the normal trigger
    const int MaxAttempts = 3;            // per monitor, per switch
    const int RetryDelayMs = 700;
    const int ProcessTimeoutMs = 15000;
    const int ExitNoEdid = 4;             // writeValueToDisplay.exe: --serial could not read any EDID
    // ---------------------------------------------------------------------------------------

    static string dir = AppDomain.CurrentDomain.BaseDirectory;
    static string logPath = Path.Combine(dir, "UltraFineSwitch.log");
    static string exe = Path.Combine(dir, "writeValueToDisplay.exe");
    static bool last;                                               // worker thread only
    static BlockingCollection<string> queue = new BlockingCollection<string>();
    static System.Windows.Forms.Timer debounce;
    static readonly object logLock = new object();

    static void Log(string m)
    {
        lock (logLock)
        {
            try
            {
                FileInfo fi = new FileInfo(logPath);
                if (fi.Exists && fi.Length > 256 * 1024) File.Delete(logPath);
                File.AppendAllText(logPath, DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss.fff ") + m + "\r\n");
            }
            catch { }
        }
    }

    // ---- USB state --------------------------------------------------------------------------

    static bool KeyboardPresent()
    {
        // Any PnP entity with this VID/PID that is not a child interface (MI_xx).
        using (ManagementObjectSearcher s = new ManagementObjectSearcher(
            "SELECT PNPDeviceID FROM Win32_PnPEntity WHERE PNPDeviceID LIKE 'USB\\\\" + KeyboardVidPid + "%'"))
        using (ManagementObjectCollection c = s.Get())
        {
            foreach (ManagementBaseObject o in c)
            {
                string id = (string)o["PNPDeviceID"];
                if (id != null && id.IndexOf("MI_", StringComparison.OrdinalIgnoreCase) < 0) return true;
            }
        }
        return false;
    }

    // ---- running writeValueToDisplay.exe ----------------------------------------------------

    static int RunExe(string args, out string output)
    {
        output = "";
        try
        {
            ProcessStartInfo psi = new ProcessStartInfo(exe, args);
            psi.CreateNoWindow = true;
            psi.UseShellExecute = false;
            psi.RedirectStandardOutput = true;
            psi.RedirectStandardError = true;
            psi.WorkingDirectory = dir;
            using (Process p = Process.Start(psi))
            {
                System.Threading.Tasks.Task<string> err = p.StandardError.ReadToEndAsync();
                System.Threading.Tasks.Task<string> outp = p.StandardOutput.ReadToEndAsync();
                if (!p.WaitForExit(ProcessTimeoutMs))
                {
                    try { p.Kill(); } catch { }
                    output = "timed out after " + ProcessTimeoutMs + " ms";
                    return -1;
                }
                p.WaitForExit();
                output = (outp.Result + " " + err.Result).Trim();
                return p.ExitCode;
            }
        }
        catch (Exception e)
        {
            output = "failed to start: " + e.Message;
            return -1;
        }
    }

    // One attempt for the UltraFine: by EDID serial; index fallback only when no EDID is readable.
    static int UltraFineAttempt(string value, out string output)
    {
        int code = RunExe("--serial " + UltraFineSerial + " " + value + " " + VendorInputCode + " " + SourceByte, out output);
        if (code == ExitNoEdid)
        {
            Log("UltraFine: no display EDID readable; falling back to display index " + UltraFineFallbackIndex);
            code = RunExe(UltraFineFallbackIndex + " " + value + " " + VendorInputCode + " " + SourceByte, out output);
        }
        return code;
    }

    static int UltraGearAttempt(string value, out string output)
    {
        return RunExe("--ultragear " + value + " " + VendorInputCode + " " + SourceByte, out output);
    }

    delegate int Attempt(string value, out string output);

    // Bounded retries for ONE monitor. Never throws; a failure only affects this monitor.
    static void SwitchMonitor(string name, string target, string value, Attempt attempt)
    {
        try
        {
            for (int i = 1; i <= MaxAttempts; i++)
            {
                string output;
                int code = attempt(value, out output);
                if (code == 0)
                {
                    // Bridge/NVAPI success means the command was delivered, not that the input changed.
                    Log(name + " -> " + target + ": command sent (attempt " + i + "). " + output);
                    return;
                }
                Log(name + " -> " + target + ": attempt " + i + "/" + MaxAttempts + " failed, exit=" + code + " " + output);
                if (i < MaxAttempts) Thread.Sleep(RetryDelayMs);
            }
            Log(name + " -> " + target + ": GIVING UP after " + MaxAttempts + " attempts");
        }
        catch (Exception e) { Log(name + " -> " + target + ": unexpected error: " + e.Message); }
    }

    // The two monitors use independent hardware paths (HID vs NVAPI), so switch them in parallel:
    // a slow or failing monitor never delays or blocks the other one.
    static void SwitchBoth(bool toDesktop)
    {
        string gearTarget = toDesktop ? "DisplayPort" : "HDMI 2";
        string fineTarget = toDesktop ? "HDMI 1" : "HDMI 2";
        string gearValue = toDesktop ? DesktopUltraGear : LaptopUltraGear;
        string fineValue = toDesktop ? DesktopUltraFine : LaptopUltraFine;

        Thread gear = new Thread(delegate() { SwitchMonitor("UltraGear", gearTarget, gearValue, UltraGearAttempt); });
        Thread fine = new Thread(delegate() { SwitchMonitor("UltraFine", fineTarget, fineValue, UltraFineAttempt); });
        gear.IsBackground = true;
        fine.IsBackground = true;
        gear.Start();
        fine.Start();
        gear.Join();
        fine.Join();
    }

    // ---- serialized worker ------------------------------------------------------------------
    // All automatic and manual switching runs here, one job at a time.

    static void WorkerLoop()
    {
        foreach (string reason in queue.GetConsumingEnumerable())
        {
            try
            {
                if (reason == "manual-desktop") { Log("Manual switch -> Desktop"); SwitchBoth(true); continue; }
                if (reason == "manual-laptop") { Log("Manual switch -> Laptop"); SwitchBoth(false); continue; }

                bool now = KeyboardPresent();
                if (now == last) continue;
                last = now;
                Log("Keyboard " + (now ? "CONNECTED (desktop active)" : "DISCONNECTED (laptop active)") + " [trigger: " + reason + "]");
                SwitchBoth(now);
            }
            catch (Exception e) { Log("Job failed [" + reason + "]: " + e.Message); }
        }
    }

    // ---- triggers ---------------------------------------------------------------------------

    static void ScheduleCheck(string reason, int delayMs)
    {
        debounce.Stop();
        debounce.Tag = reason;
        debounce.Interval = delayMs;
        debounce.Start();
    }

    // Top-level hidden window: receives the system-wide WM_DEVICECHANGE broadcast.
    sealed class DeviceWatcher : NativeWindow
    {
        const int WM_DEVICECHANGE = 0x0219;
        const int DBT_DEVNODES_CHANGED = 0x0007;
        const int DBT_DEVICEARRIVAL = 0x8000;
        const int DBT_DEVICEREMOVECOMPLETE = 0x8004;
        readonly Action onChange;

        public DeviceWatcher(Action onChange)
        {
            this.onChange = onChange;
            CreateHandle(new CreateParams());
        }

        protected override void WndProc(ref Message m)
        {
            if (m.Msg == WM_DEVICECHANGE)
            {
                int w = m.WParam.ToInt32();
                if (w == DBT_DEVNODES_CHANGED || w == DBT_DEVICEARRIVAL || w == DBT_DEVICEREMOVECOMPLETE) onChange();
            }
            base.WndProc(ref m);
        }
    }

    [STAThread]
    static void Main()
    {
        bool created;
        using (Mutex mutex = new Mutex(true, "Local\\UltraFineUsbWatch_Mutex", out created))
        {
            if (!created) return;
            Application.EnableVisualStyles();

            if (!File.Exists(exe)) { MessageBox.Show("writeValueToDisplay.exe not found next to this program:\n" + exe); return; }

            try { last = KeyboardPresent(); } catch (Exception e) { Log("Initial check failed: " + e.Message); }
            Log("Started. Keyboard present=" + last);

            Thread worker = new Thread(WorkerLoop);
            worker.IsBackground = true;
            worker.Start();

            NotifyIcon tray = new NotifyIcon();
            try { tray.Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch { tray.Icon = SystemIcons.Application; }
            tray.Text = "Monitor USB Auto-Switch (Running)";
            ContextMenuStrip menu = new ContextMenuStrip();
            menu.Items.Add("Switch both monitors to Desktop", null, (s, e) => queue.Add("manual-desktop"));
            menu.Items.Add("Switch both monitors to Laptop", null, (s, e) => queue.Add("manual-laptop"));
            menu.Items.Add("Open log", null, (s, e) => { try { Process.Start("notepad.exe", logPath); } catch { } });
            menu.Items.Add("-");
            menu.Items.Add("Exit", null, (s, e) => { tray.Visible = false; Application.Exit(); });
            tray.ContextMenuStrip = menu;
            tray.Visible = true;

            debounce = new System.Windows.Forms.Timer();
            debounce.Tick += (s, e) =>
            {
                debounce.Stop();
                string reason = debounce.Tag as string;
                queue.Add(reason == null ? "event" : reason);
            };

            DeviceWatcher watcher = new DeviceWatcher(() => ScheduleCheck("usb-event", DebounceMs));

            System.Windows.Forms.Timer poll = new System.Windows.Forms.Timer();
            poll.Interval = SafetyPollMs;
            poll.Tick += (s, e) => queue.Add("safety-poll");
            poll.Start();

            PowerModeChangedEventHandler onPower = (s, e) =>
            {
                if (e.Mode == PowerModes.Resume) ScheduleCheck("resume", ResumeDelayMs);
            };
            SystemEvents.PowerModeChanged += onPower;

            Application.Run();

            SystemEvents.PowerModeChanged -= onPower;
            poll.Stop();
            debounce.Stop();
            queue.CompleteAdding();
            watcher.DestroyHandle();
            tray.Dispose();
        }
    }
}
