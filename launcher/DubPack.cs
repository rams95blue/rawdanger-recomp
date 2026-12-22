// Extra voices: the 30 silent English lines are published (dub/pack/dub_pack.zip on main); the unvoiced lines are not ready yet.
// When neither place has a pack, the build's quiet fetch (Quiet) goes on without a word.
// No button (v0.10.29): building the Enhanced Edition fetches them by itself; Download stays for a later use.
// Extra voices, the AI dub's pack (dub\README.md): the lines the kit made (dub\final: the silent English lines; dub\final_text: the
// unvoiced lines in English and Japanese), downloaded as one zip from the project's GitHub release "dub-pack" (dub_pack.zip,
// made by dub\dub.py pack) and unpacked into dub\. The unvoiced lines play at once (the engine reads dub\final_text); the
// silent English lines go into the Enhanced Edition's voices when it is built again.
using System;
using System.Drawing;
using System.IO;
using System.IO.Compression;
using System.Net;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace RawDangerLauncher
{
    public static class DubPack
    {
        // v0.10.29: the pack lives in the repository (dub\pack\dub_pack.zip on main), the release "dub-pack" as a second place
        public static readonly string[] Urls = {
            "https://raw.githubusercontent.com/rams95blue/rawdanger-recomp/main/dub/pack/dub_pack.zip",
            "https://github.com/rams95blue/rawdanger-recomp/releases/download/dub-pack/dub_pack.zip" };
        public static string Url = Urls[0];   // the one that answered
        public static string Folder { get { return Path.Combine(Settings.ExeDir, "dub"); } }
        public static string TextFolder { get { return Path.Combine(Folder, "final_text"); } }

        // what is in dub\ now: "" when nothing
        public static string Installed()
        {
            int silent = 0, en = 0, ja = 0;
            try
            {
                string f = Path.Combine(Folder, "final");
                if (Directory.Exists(f)) silent = Directory.GetFiles(f, "*.wav").Length;
                if (Directory.Exists(Path.Combine(TextFolder, "en"))) en = Directory.GetFiles(Path.Combine(TextFolder, "en"), "*.wav").Length;
                if (Directory.Exists(Path.Combine(TextFolder, "ja"))) ja = Directory.GetFiles(Path.Combine(TextFolder, "ja"), "*.wav").Length;
            }
            catch (Exception) { }
            if (silent + en + ja == 0) return "";
            return Lang.L(silent + " silent lines, " + en + " English and " + ja + " Japanese unvoiced lines",
                          "無音だった台詞 " + silent + "、音声のない台詞 英語 " + en + " / 日本語 " + ja);
        }

        // v0.10.28: before an Enhanced Edition build, without a question: GitHub is asked (HEAD, 10 s at most) whether the release
        // "dub-pack" has dub_pack.zip; none there, no network or any error: nothing is said and the build goes on. A pack already
        // unpacked from the same file (its ETag / size and date, in dub\pack_source.txt) is not fetched again.
        public static void Quiet(IWin32Window owner)
        {
            string stamp = null;
            foreach (string u in Urls)
            {
                stamp = Ask(u);
                if (stamp != null) { Url = u; break; }
            }
            if (stamp == null) return;
            string mark = Path.Combine(Folder, "pack_source.txt");
            try { if (Installed() != "" && File.Exists(mark) && File.ReadAllText(mark).Trim() == stamp) { Program.Trace("extra voices: up to date"); return; } }
            catch (Exception) { }
            if (Download(owner, true))
            {
                try { File.WriteAllText(mark, stamp); } catch (Exception) { }
                Program.Trace("extra voices: unpacked from " + Url + " (" + Installed() + ")");
            }
        }

        // the pack's stamp at one place (its ETag, or size and date), null when it is not there or cannot be reached
        static string Ask(string url)
        {
            string stamp;
            try
            {
                ServicePointManager.SecurityProtocol = (SecurityProtocolType)3072;   // TLS 1.2
                HttpWebRequest q = (HttpWebRequest)WebRequest.Create(url);
                q.Method = "HEAD";
                q.Timeout = 10000;
                q.AllowAutoRedirect = true;
                q.UserAgent = "RawDangerPC/" + Program.Version + " (extra voices)";
                using (HttpWebResponse r = (HttpWebResponse)q.GetResponse())
                {
                    if (r.StatusCode != HttpStatusCode.OK) { Program.Trace("extra voices: " + url + ": " + (int)r.StatusCode); return null; }
                    string etag = r.Headers["ETag"];
                    stamp = !string.IsNullOrEmpty(etag) ? etag : r.ContentLength + " " + r.LastModified.ToUniversalTime().ToString("s");
                }
            }
            catch (Exception e) { Program.Trace("extra voices: " + url + ": none there or no network (" + e.Message + ")"); return null; }
            return stamp;
        }

        // quiet: no message at the end (the build's own fetch); true when the pack was unpacked
        public static bool Download(IWin32Window owner, bool quiet = false)
        {
            using (Form f = new Form())
            {
                f.Text = Lang.L("Extra voices", "追加ボイス");
                f.FormBorderStyle = FormBorderStyle.FixedDialog;
                f.StartPosition = FormStartPosition.CenterParent;
                f.ClientSize = new Size(460, 120);
                f.MaximizeBox = f.MinimizeBox = false;
                Label l = new Label();
                l.SetBounds(16, 14, 428, 40);
                l.Text = Lang.L("Downloading Extra voices from GitHub...", "GitHub から追加ボイスをダウンロードしています…");
                ProgressBar bar = new ProgressBar();
                bar.SetBounds(16, 60, 428, 20);
                Button cancel = new Button();
                cancel.SetBounds(344, 86, 100, 26);
                cancel.Text = Lang.L("Cancel", "キャンセル");
                f.Controls.Add(l); f.Controls.Add(bar); f.Controls.Add(cancel);
                string temp = Path.Combine(Path.GetTempPath(), "RawDangerPC-dub_pack.zip");
                string result = null;
                bool ok = false;
                WebClient wc = new WebClient();
                cancel.Click += delegate { wc.CancelAsync(); };
                wc.Headers[HttpRequestHeader.UserAgent] = "RawDangerPC/" + Program.Version + " (extra voices)";
                wc.DownloadProgressChanged += delegate(object s, DownloadProgressChangedEventArgs e)
                {
                    bar.Value = Math.Max(0, Math.Min(100, e.ProgressPercentage));
                    l.Text = Lang.L("Downloading the voice pack from GitHub... ", "ダウンロード中… ") + (e.BytesReceived >> 20) + " MB"
                             + (e.TotalBytesToReceive > 0 ? " / " + (e.TotalBytesToReceive >> 20) + " MB" : "");
                };
                wc.DownloadFileCompleted += delegate(object s, System.ComponentModel.AsyncCompletedEventArgs e)
                {
                    if (e.Cancelled) { result = ""; f.Close(); return; }
                    if (e.Error != null)
                    {
                        HttpWebResponse r = (e.Error is WebException) ? ((WebException)e.Error).Response as HttpWebResponse : null;
                        result = r != null && r.StatusCode == HttpStatusCode.NotFound
                            ? Lang.L("Extra voices are not on GitHub yet (the release \"dub-pack\" with dub_pack.zip).", "GitHub にまだ追加ボイスがありません（リリース「dub-pack」の dub_pack.zip）。")
                            : Lang.L("The download failed: ", "ダウンロードに失敗しました: ") + e.Error.Message;
                        f.Close();
                        return;
                    }
                    l.Text = Lang.L("Unpacking into dub\\ ...", "dub\\ に展開しています…");
                    bar.Style = ProgressBarStyle.Marquee;
                    cancel.Enabled = false;
                    Thread t = new Thread((ThreadStart)delegate
                    {
                        string done;
                        try { done = Unpack(temp); ok = true; }
                        catch (Exception ex) { done = Lang.L("Extra voices could not be unpacked: ", "追加ボイスを展開できませんでした: ") + ex.Message; }
                        try { File.Delete(temp); } catch (Exception) { }
                        f.BeginInvoke((MethodInvoker)delegate { result = done; f.Close(); });
                    });
                    t.IsBackground = true;
                    t.Start();
                };
                f.Shown += delegate
                {
                    ServicePointManager.SecurityProtocol = (SecurityProtocolType)3072;   // TLS 1.2
                    wc.DownloadFileAsync(new Uri(Url), temp);
                };
                f.ShowDialog(owner);
                wc.Dispose();
                if (!quiet && !string.IsNullOrEmpty(result)) MessageBox.Show(owner, result, Lang.L("Extra voices", "追加ボイス"));
                return ok;
            }
        }

        // the zip's final\ and final_text\ into dub\ (files of the same name replaced); what was done, for the message
        static string Unpack(string zip)
        {
            int files = 0;
            // v0.10.29: what the last pack put in (dub\pack_files.txt): a line the new pack no longer has (a take taken out) goes, so
            // the game is silent there again; files that did not come from a pack (the kit's own picks) are never touched
            string listPath = Path.Combine(Folder, "pack_files.txt");
            var before = new System.Collections.Generic.HashSet<string>(StringComparer.OrdinalIgnoreCase);
            try { if (File.Exists(listPath)) foreach (string l in File.ReadAllLines(listPath)) if (l.Trim() != "") before.Add(l.Trim()); } catch (Exception) { }
            var now = new System.Collections.Generic.List<string>();
            using (ZipArchive z = ZipFile.OpenRead(zip))
            {
                foreach (ZipArchiveEntry e in z.Entries)
                {
                    string rel = e.FullName.Replace('/', '\\');
                    if (e.Name == "" || rel.Contains("..")) continue;
                    if (!(rel.StartsWith("final\\") || rel.StartsWith("final_text\\") || rel == "dub_pack.json")) continue;
                    string to = Path.Combine(Folder, rel);
                    Directory.CreateDirectory(Path.GetDirectoryName(to));
                    e.ExtractToFile(to, true);
                    now.Add(rel);
                    before.Remove(rel);
                    files++;
                }
            }
            foreach (string gone in before)
                try { string f = Path.Combine(Folder, gone); if (!gone.Contains("..") && File.Exists(f)) { File.Delete(f); Program.Trace("extra voices: no longer in the pack: " + gone); } }
                catch (Exception) { }
            try { File.WriteAllLines(listPath, now.ToArray()); } catch (Exception) { }
            return Lang.L("Extra voices are in dub\\ (" + files + " files: " + Installed() + ").\n\nThe lines that had no voice are spoken from the next start of the game. "
                          + "The silent English lines go into the Enhanced Edition when it is built again (Rebuild).",
                          "追加ボイスを dub\\ に入れました（" + files + " ファイル: " + Installed() + "）。\n\n音声のなかった台詞は次回のゲーム起動から再生されます。"
                          + "無音だった英語の台詞は、強化版を再ビルドすると組み込まれます。");
        }
    }
}
