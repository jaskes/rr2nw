// Build with the Windows .NET Framework compiler. No SDK is needed to play.
using System;
using System.Diagnostics;
using System.IO;
using System.Windows.Forms;

[assembly: System.Reflection.AssemblyTitle("RR2NW — Закрытые планеты")]
[assembly: System.Reflection.AssemblyDescription("Оригинальные файлы игры разработаны компанией Logos.")]

internal static class Launcher
{
    static readonly string Root = AppDomain.CurrentDomain.BaseDirectory;
    static readonly string Title = "RR2NW — Закрытые планеты";

    static bool IsGame(string path)
    {
        if (String.IsNullOrEmpty(path) || !File.Exists(Path.Combine(path, "game.cfg"))
            || !File.Exists(Path.Combine(path, "LEVEL0.SC"))) return false;
        foreach (string map in new[] { "01D", "01N", "02D", "02N", "03N", "04D", "05D", "06N", "07N" })
            if (!File.Exists(Path.Combine(path, "Level." + map, "1.sce"))) return false;
        return true;
    }

    static string Choose()
    {
        using (var dialog = new FolderBrowserDialog())
        {
            dialog.Description = "Выберите папку оригинальной игры «Русская рулетка II» с game.cfg, LEVEL0.SC и папками Level.*";
            dialog.ShowNewFolderButton = false;
            return dialog.ShowDialog() == DialogResult.OK ? dialog.SelectedPath : null;
        }
    }

    // Values are full Windows paths, including the possible trailing slash of a drive root.
    static string Quote(string path)
    {
        if (path.IndexOf('"') >= 0) throw new ArgumentException("Недопустимый путь.");
        return "\"" + path + new string('\\', path.Length - path.TrimEnd('\\').Length) + "\"";
    }

    static ProcessStartInfo Command(string file, string args, string profile)
    {
        string exe = Path.Combine(Root, file);
        if (!File.Exists(exe)) throw new FileNotFoundException("Распакуйте архив целиком. Не найден файл " + file);
        return new ProcessStartInfo(exe, args) { WorkingDirectory = profile, UseShellExecute = false };
    }

    [STAThread]
    static int Main(string[] args)
    {
        bool prepareOnly = Array.IndexOf(args, "--prepare-only") >= 0;
        bool smoke = Array.IndexOf(args, "--runtime-smoke") >= 0;
        bool interactive = !prepareOnly && !smoke;
        try
        {
            string profile = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                                          @"RR2NW\Preview3");
            string data = null;
            bool software = false;
            for (int i = 0; i < args.Length; ++i)
            {
                switch (args[i])
                {
                    case "--data-dir": data = Path.GetFullPath(args[++i]); break;
                    case "--profile-dir": profile = Path.GetFullPath(args[++i]); break;
                    case "--software": software = true; break;
                    case "--prepare-only": case "--runtime-smoke": break;
                    default: throw new ArgumentException("Неизвестный параметр " + args[i]);
                }
            }
            string revision = File.ReadAllText(Path.Combine(Root, "revision.txt")).Trim();
            if (!System.Text.RegularExpressions.Regex.IsMatch(revision, "^[a-f0-9]{40}$"))
                throw new InvalidDataException("Повреждён revision.txt. Распакуйте архив повторно.");
            if (interactive)
            {
                Application.EnableVisualStyles();
                if ((Control.ModifierKeys & Keys.Control) != 0) software = true;
                if ((Control.ModifierKeys & Keys.Shift) != 0)
                {
                    data = Choose();
                    if (data == null) return 0;
                }
            }
            // Always use the files beside this launcher unless explicitly overridden.
            // Ignore saved paths from older, engine-only releases.
            data = data ?? Path.Combine(Root, "data");
            string placement = Path.Combine(Root, "placement");
            if (!IsGame(data) || !File.Exists(Path.Combine(placement, "mod.json"))
                || !File.Exists(Path.Combine(Root, @"engine\campaign.sha256"))
                || !File.Exists(Path.Combine(Root, @"engine\rr2nw.exe")))
            {
                if (interactive) MessageBox.Show(
                    "Не найден полный комплект игры. Распакуйте архив целиком в новую папку и запустите RR2NW.exe.",
                    Title, MessageBoxButtons.OK, MessageBoxIcon.Error);
                return 2;
            }
            if (prepareOnly) return 0;
            Directory.CreateDirectory(Path.Combine(profile, "diagnostics"));
            Directory.CreateDirectory(Path.Combine(profile, "saves"));
            string options = "--new-movement --data-dir " + Quote(data)
                + " --save-dir saves --diagnostics-dir diagnostics "
                + (software ? "--settings-file settings-software.ini" : "--prefer-qhd --settings-file settings.ini");
            if (smoke) options += " --runtime-smoke --start-level Level.03N";
            var game = Command(@"engine\rr2nw.exe", options, profile);
            if (smoke) game.CreateNoWindow = true;
            using (var child = Process.Start(game))
            {
                child.WaitForExit();
                if (interactive && child.ExitCode != 0)
                    MessageBox.Show("Игра завершилась с ошибкой. Журнал в " + Path.Combine(profile, "diagnostics") +
                        "\nДля запуска в 640×480 удерживайте Ctrl при открытии RR2NW.exe.", Title);
                return child.ExitCode;
            }
        }
        catch (Exception error)
        {
            if (interactive) MessageBox.Show(error.Message, Title, MessageBoxButtons.OK, MessageBoxIcon.Error);
            return 1;
        }
    }
}
