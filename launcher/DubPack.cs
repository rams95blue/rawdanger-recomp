// NOT READY YET (work in progress): no voice pack is published; the button says so when GitHub has none.
// The AI dub's voice pack (dub\README.md): the lines the kit made (dub\final: the silent English lines; dub\final_text: the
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
        public const string Url = "https://github.com/rams95blue/rawdanger-recomp/releases/download/dub-pack/dub_pack.zip";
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

        // Asked when the Enhanced Edition is about to be built and dub\ has no voice pack: Yes downloads it (then the build goes on),
        // No builds without it, Ignore = no and never ask again, Cancel = no build
        public static DialogResult Offer(IWin32Window owner)
        {
            using (Form f = new Form())
            {
                f.Text = Lang.L("Voice pack (AI dub)", "ボイスパック（AI 吹き替え）");
                f.FormBorderStyle = FormBorderStyle.FixedDialog;
                f.StartPosition = FormStartPosition.CenterParent;
                f.MaximizeBox = f.MinimizeBox = false;
                f.ClientSize = new Size(560, 250);
                Label l = new Label();
                l.SetBounds(16, 14, 528, 180);
                l.Text = Lang.L(
                    "The voice pack gives voices to lines the game leaves silent, made with an AI voice model from each character's own recorded lines:\n\n"
                    + "  - The silent English lines: about 30 lines whose US recording is only silence (name calls, a few NPCs). They go into this build's English voices.\n"
                    + "  - The lines with no recording at all (thoughts, examined things, NPC talk), in English and Japanese, played when their text box opens. NOT READY YET: not in the pack until they are done.\n\n"
                    + "Download it from GitHub before building? Without it the game is built as before; the button \"Voice pack\" in the header gets it later (then build again).",
                    "ボイスパックは、ゲームで無音になっている台詞に、各キャラクター自身の録音から AI 音声モデルで作った声を付けます。\n\n"
                    + "  - 無音の英語台詞：米国版の録音が無音の約 30 行（名前の呼びかけ、一部の NPC）。このビルドの英語音声に組み込まれます。\n"
                    + "  - 録音のない台詞（考え、調べた物、NPC の会話）を英語と日本語で。テキストボックスが開くと再生。準備中：完成までパックに入りません。\n\n"
                    + "ビルドの前に GitHub からダウンロードしますか？ なしでも従来どおりビルドされます。後からヘッダーの「ボイスパック」ボタンで入手できます（その後再ビルド）。");
                f.Controls.Add(l);
                string[] texts = { Lang.L("Download, then build", "ダウンロードしてビルド"), Lang.L("Build without it", "なしでビルド"), Lang.L("Don't ask again", "今後確認しない"), Lang.L("Cancel", "キャンセル") };
                DialogResult[] results = { DialogResult.Yes, DialogResult.No, DialogResult.Ignore, DialogResult.Cancel };
                int[] widths = { 170, 130, 120, 90 };
                int x = 16;
                for (int i = 0; i < 4; i++)
                {
                    Button b = new Button();
                    b.SetBounds(x, 206, widths[i], 30);
                    b.Text = texts[i];
                    b.DialogResult = results[i];
                    f.Controls.Add(b);
                    x += widths[i] + 8;
                    if (i == 0) f.AcceptButton = b;
                    if (i == 3) f.CancelButton = b;
                }
                DialogResult r = f.ShowDialog(owner);
                if (r == DialogResult.Yes) Download(owner);
                return r;
            }
        }

        public static void Download(IWin32Window owner)
        {
            using (Form f = new Form())
            {
                f.Text = Lang.L("Voice pack", "ボイスパック");
                f.FormBorderStyle = FormBorderStyle.FixedDialog;
                f.StartPosition = FormStartPosition.CenterParent;
                f.ClientSize = new Size(460, 120);
                f.MaximizeBox = f.MinimizeBox = false;
                Label l = new Label();
                l.SetBounds(16, 14, 428, 40);
                l.Text = Lang.L("Downloading the voice pack from GitHub...", "GitHub からボイスパックをダウンロードしています…");
                ProgressBar bar = new ProgressBar();
                bar.SetBounds(16, 60, 428, 20);
                Button cancel = new Button();
                cancel.SetBounds(344, 86, 100, 26);
                cancel.Text = Lang.L("Cancel", "キャンセル");
                f.Controls.Add(l); f.Controls.Add(bar); f.Controls.Add(cancel);
                string temp = Path.Combine(Path.GetTempPath(), "RawDangerPC-dub_pack.zip");
                string result = null;
                WebClient wc = new WebClient();
                cancel.Click += delegate { wc.CancelAsync(); };
                wc.Headers[HttpRequestHeader.UserAgent] = "RawDangerPC/" + Program.Version + " (voice pack)";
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
                            ? Lang.L("There is no voice pack on GitHub yet (the release \"dub-pack\" with dub_pack.zip).", "GitHub にまだボイスパックがありません（リリース「dub-pack」の dub_pack.zip）。")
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
                        try { done = Unpack(temp); }
                        catch (Exception ex) { done = Lang.L("The voice pack could not be unpacked: ", "展開できませんでした: ") + ex.Message; }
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
                if (!string.IsNullOrEmpty(result)) MessageBox.Show(owner, result, Lang.L("Voice pack", "ボイスパック"));
            }
        }

        // the zip's final\ and final_text\ into dub\ (files of the same name replaced); what was done, for the message
        static string Unpack(string zip)
        {
            int files = 0;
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
                    files++;
                }
            }
            return Lang.L("The voice pack is in dub\\ (" + files + " files: " + Installed() + ").\n\nThe lines that had no voice are spoken from the next start of the game. "
                          + "The silent English lines go into the Enhanced Edition when it is built again (Rebuild).",
                          "ボイスパックを dub\\ に入れました（" + files + " ファイル: " + Installed() + "）。\n\n音声のなかった台詞は次回のゲーム起動から再生されます。"
                          + "無音だった英語の台詞は、強化版を再ビルドすると組み込まれます。");
        }
    }
}
