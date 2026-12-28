// Build with the Windows .NET Framework compiler. No SDK is needed to play.
using System;
using System.Diagnostics;
using System.IO;
using System.Text;
using System.Windows.Forms;

internal static class Launcher
{
    static readonly string Root = AppDomain.CurrentDomain.BaseDirectory;
    static readonly string Title = "RR2NW — Закрытые планеты";

    static bool IsGame(string path)
    {
        if (String.IsNullOrEmpty(path) || !File.Exists(Path.Combine(path, "game.cfg"))
            || !File.Exists(Path.Combine(path, "LEVEL0.SC"))) return false;
        foreach (string map in new[] { "01D", "01N", "02D", "02N", "03N", "04D", "05D", "06N", "07N" })
            if (!Directory.Exists(Path.Combine(path, "Level." + map))) return false;
        return true;
    }

    static string Locate(string selection)
    {
        if (File.Exists(selection))
        {
            string saved = File.ReadAllText(selection);
            if (IsGame(saved)) return saved;
        }
        foreach (string path in new[] { Root, Path.GetFullPath(Path.Combine(Root, "..")), Path.Combine(Root, "data") })
            if (IsGame(path)) return path;
        string found = null;
        foreach (var drive in DriveInfo.GetDrives())
        {
            if (drive.DriveType != DriveType.Fixed) continue;
            string path = Path.Combine(drive.Name, "Games", "The Next Worlds");
            if (!IsGame(path)) continue;
            if (found != null) return null;
            found = path;
        }
        return found;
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

    static bool Prepare(string data, string profile, string placement)
    {
        var info = Command(@"prepare\python.exe",
            "-I -B -X utf8 " + Quote(Path.Combine(Root, @"prepare\build_campaign_placement_pack.py"))
            + " " + Quote(data) + " " + Quote(placement), profile);
        info.CreateNoWindow = true;
        info.RedirectStandardError = true;
        info.StandardErrorEncoding = Encoding.UTF8;
        using (var process = Process.Start(info))
        {
            string log = process.StandardError.ReadToEnd();
            process.WaitForExit();
            if (process.ExitCode == 0 && File.Exists(Path.Combine(placement, "mod.json"))) return true;
            File.WriteAllText(Path.Combine(profile, "prepare.log"), log);
            return false;
        }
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
                                          @"RR2NW\Preview");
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
            string selection = Path.Combine(profile, "data.txt");
            string placement = "placement-" + revision.Substring(0, 12);
            if (interactive)
            {
                Application.EnableVisualStyles();
                if ((Control.ModifierKeys & Keys.Control) != 0) software = true;
                if ((Control.ModifierKeys & Keys.Shift) != 0) data = Choose();
                else if (data == null) data = Locate(selection) ?? Choose();
            }
            else if (data == null && File.Exists(selection)) data = File.ReadAllText(selection);
            while (true)
            {
                if (data == null) return interactive ? 0 : 2;
                bool valid = IsGame(data);
                if (valid)
                {
                    Directory.CreateDirectory(profile);
                    if (Prepare(data, profile, Path.Combine(profile, placement))) break;
                }
                if (!interactive) return valid ? 3 : 2;
                string why = valid ? "Не удалось подготовить кампанию. Нужна полная русская версия игры от «Буки». Подробности в "
                    + Path.Combine(profile, "prepare.log") : "В выбранной папке не найдены файлы и девять карт оригинальной игры.";
                if (MessageBox.Show(why + "\n\nВыбрать другую папку?", Title,
                    MessageBoxButtons.YesNo, MessageBoxIcon.Warning) != DialogResult.Yes) return 2;
                data = Choose();
            }
            if (!File.Exists(selection) || File.ReadAllText(selection) != data) File.WriteAllText(selection, data);
            if (prepareOnly) return 0;
            Directory.CreateDirectory(Path.Combine(profile, "diagnostics"));
            Directory.CreateDirectory(Path.Combine(profile, "saves"));
            string options = "--new-movement --data-dir " + Quote(data) + " --mod-dir " + placement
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
