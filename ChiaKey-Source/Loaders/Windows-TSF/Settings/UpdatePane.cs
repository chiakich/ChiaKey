using System;
using System.Drawing;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace ChiaKey.Settings
{
    internal sealed class UpdatePane : Panel
    {
        private readonly UpdateService service = UpdateService.Default();

        private sealed class Section : GroupBox
        {
            internal readonly CheckBox automatic = new CheckBox();
            internal readonly Label latest = new Label(), current = new Label(), checkedAt = new Label(), status = new Label();
            internal readonly Button check = new Button(), install = new Button();
            internal readonly FlowLayoutPanel options = new FlowLayoutPanel();
            internal UpdateOffer offer;
            internal bool busy;

            internal Section(string title, string option)
            {
                SuspendLayout();
                DoubleBuffered = true;
                UseCompatibleTextRendering = true;
                Text = title;
                Dock = DockStyle.Top;
                AutoSize = true;
                AutoSizeMode = AutoSizeMode.GrowAndShrink;
                Padding = new Padding(12, 6, 12, 10);
                Margin = new Padding(0, 0, 0, 12);
                TableLayoutPanel rows = new TableLayoutPanel {
                    Dock = DockStyle.Top, AutoSize = true, ColumnCount = 3, RowCount = 5,
                    Margin = Padding.Empty, Padding = Padding.Empty };
                rows.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
                rows.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
                rows.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
                for (int i = 0; i < 5; ++i) rows.RowStyles.Add(new RowStyle(SizeType.AutoSize));
                Row(rows, Ui.Text("最新版本："), latest, 0);
                Row(rows, Ui.Text("目前版本："), current, 1);
                Row(rows, Ui.Text("上次檢查："), checkedAt, 2);
                latest.Text = Ui.Text("尚未檢查"); checkedAt.Text = Ui.Text("尚未檢查");
                automatic.Text = option; automatic.AutoSize = true;
                automatic.UseCompatibleTextRendering = true;
                automatic.Margin = new Padding(0, 8, 0, 4);
                options.AutoSize = true; options.Dock = DockStyle.Fill;
                options.Margin = Padding.Empty;
                options.Controls.Add(automatic);
                rows.Controls.Add(options, 0, 3); rows.SetColumnSpan(options, 3);
                check.Text = Ui.Text("檢查更新");
                install.Text = Ui.Text("下載安裝");
                foreach (Button button in new[] { check, install })
                {
                    button.FlatStyle = FlatStyle.System;
                    button.UseVisualStyleBackColor = true;
                    button.AutoSize = true;
                    button.AutoSizeMode = AutoSizeMode.GrowAndShrink;
                    button.MinimumSize = new Size(112, 30);
                    button.Margin = new Padding(12, 0, 0, 4);
                }
                rows.Controls.Add(check, 2, 0); rows.Controls.Add(install, 2, 1);
                status.AutoSize = true; status.UseCompatibleTextRendering = true;
                status.Margin = new Padding(0, 4, 0, 0);
                status.Visible = false;
                status.TextChanged += delegate { status.Visible = status.Text.Length > 0; };
                rows.Controls.Add(status, 0, 4); rows.SetColumnSpan(status, 3);
                rows.SizeChanged += delegate { status.MaximumSize = new Size(rows.ClientSize.Width, 0); };
                Controls.Add(rows);
                Buttons();
                ResumeLayout(true);
            }

            private void Row(TableLayoutPanel rows, string text, Label value, int row)
            {
                Label caption = new Label { Text = text, AutoSize = true,
                    UseCompatibleTextRendering = true, Margin = new Padding(0, 4, 6, 4) };
                value.AutoSize = true; value.UseCompatibleTextRendering = true;
                value.Margin = new Padding(0, 4, 0, 4);
                value.Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right;
                value.AutoEllipsis = true;
                rows.Controls.Add(caption, 0, row); rows.Controls.Add(value, 1, row);
            }

            internal void Buttons()
            {
                check.Enabled = !busy;
                install.Visible = offer != null;
                install.Enabled = !busy && offer != null;
            }
        }

        private readonly Section app;
        private readonly Section lexicon;
        private readonly CheckBox beta = new CheckBox { Text = Ui.Text("接受 Beta 版"), AutoSize = true,
            UseCompatibleTextRendering = true, Margin = new Padding(16, 8, 0, 4) };

        internal UpdatePane(Action changed)
        {
            SuspendLayout();
            DoubleBuffered = true;
            AutoScroll = true;
            app = new Section(Ui.Text("輸入法更新"), Ui.Text("自動檢查輸入法更新"));
            lexicon = new Section(Ui.Text("詞庫更新"), Ui.Text("自動更新詞庫"));
            TableLayoutPanel sections = new TableLayoutPanel { Dock = DockStyle.Top, AutoSize = true,
                ColumnCount = 1, RowCount = 2, Padding = new Padding(16), Margin = Padding.Empty };
            sections.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
            sections.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            sections.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            sections.Controls.Add(app, 0, 0); sections.Controls.Add(lexicon, 0, 1);
            Controls.Add(sections);
            app.automatic.Checked = service.Preferences.GetBool("AutoUpdateApp", true);
            lexicon.automatic.Checked = service.Preferences.GetBool("AutoUpdateLexicon", true);
            beta.Checked = service.Preferences.GetBool("IncludeBetaReleases", false);
            app.options.Controls.Add(beta);
            beta.CheckedChanged += async delegate
            {
                changed();
                app.offer = null; app.Buttons();
                if (Visible) await Check(app, false);
            };
            app.automatic.CheckedChanged += delegate { changed(); };
            lexicon.automatic.CheckedChanged += delegate { changed(); };
            app.check.Click += async delegate { await Check(app, false); };
            lexicon.check.Click += async delegate { await Check(lexicon, true); };
            app.install.Click += async delegate { await Install(app, false); };
            lexicon.install.Click += async delegate { await Install(lexicon, true); };
            VisibleChanged += async delegate
            {
                // switching tabs back and forth should not hit GitHub each time; the button still does
                if (!Visible || DateTime.UtcNow - shownCheckAt < ShownCheckInterval) return;
                shownCheckAt = DateTime.UtcNow;
                await Task.WhenAll(Check(app, false), Check(lexicon, true, true));
            };
            app.current.Text = service.AppReleaseVersion;
            lexicon.current.Text = Ui.Text("尚未檢查");
            ResumeLayout(true);
        }

        private static readonly TimeSpan ShownCheckInterval = TimeSpan.FromMinutes(10);
        private DateTime shownCheckAt = DateTime.MinValue;

        private void RefreshCurrent()
        {
            app.current.Text = service.AppReleaseVersion;
            try { lexicon.current.Text = service.CurrentLexiconVersion(); }
            catch (Exception error) { lexicon.status.Text = Ui.Text("無法讀取詞庫：") + error.Message; }
        }

        private void SetBusy(Section section, bool isLexicon, bool busy)
        {
            section.busy = busy;
            if (!IsDisposed)
            {
                section.Buttons();
                if (!isLexicon) beta.Enabled = !busy;
            }
        }

        private async Task ShowLexiconPackageVersion(Section section)
        {
            try
            {
                string latest = "", checkedAt = "";
                string version = await Task.Run(delegate { return service.LexiconPackageVersion(out latest, out checkedAt); });
                if (IsDisposed) return;
                section.current.Text = version;
                if (latest != "") section.latest.Text = latest;
                if (checkedAt != "") section.checkedAt.Text = checkedAt;
            }
            catch (Exception error) { if (!IsDisposed) section.status.Text = Ui.Text("無法讀取詞庫：") + error.Message; }
        }

        // A V2 build's tool checks, installs and reloads in one step, so there is no offer to show.
        private async Task CheckLexiconPackage(Section section)
        {
            section.offer = null;
            SetBusy(section, true, true);
            section.status.Text = Ui.Text("正在檢查更新…");
            try
            {
                bool tooRecent = false;
                string latest = "", checkedAt = "";
                int status = await Task.Run(delegate { return service.UpdateLexiconPackageNow(out tooRecent); });
                string version = await Task.Run(delegate { return service.LexiconPackageVersion(out latest, out checkedAt); });
                if (IsDisposed) return;
                section.current.Text = version;
                if (latest != "") section.latest.Text = latest;
                if (checkedAt != "") section.checkedAt.Text = checkedAt;
                // also after the bundled package was installed, which exits 0
                section.status.Text = tooRecent ? Ui.Text("新版詞庫發佈未滿三天，滿三天後才會安裝。") :
                    status == 0 ? Ui.Text("詞庫已更新。") :
                    status == 3 ? Ui.Text("已是最新版本。") :
                    status == 4 ? Ui.Text("另一個詞庫更新正在進行，請稍後再試。") :
                    Ui.Text("檢查失敗：") + "exit " + status;
            }
            catch (Exception error) { if (!IsDisposed) section.status.Text = Ui.Text("檢查失敗：") + error.Message; }
            finally { SetBusy(section, true, false); }
        }

        private async Task Check(Section section, bool isLexicon, bool shown = false)
        {
            if (section.busy || IsDisposed) return;
            if (isLexicon)
            {
                // showing the pane only reads the installed version; installing waits for the button
                if (!service.HasLexiconPackageTool) return;
                if (shown) await ShowLexiconPackageVersion(section);
                else await CheckLexiconPackage(section);
                return;
            }
            bool includeBeta = beta.Checked;
            section.offer = null;
            SetBusy(section, false, true);
            section.status.Text = Ui.Text("正在檢查更新…");
            try
            {
                section.current.Text = service.AppReleaseVersion;
                UpdateOffer offer = await Task.Run(delegate { return service.CheckApp(includeBeta, false); });
                if (IsDisposed) return;
                section.latest.Text = offer == null ? Ui.Text("無可用版本") : offer.Version;
                bool newer = offer != null &&
                    UpdateService.CompareAppVersions(offer.Version, service.AppUpdateVersion) > 0;
                section.offer = newer ? offer : null;
                section.checkedAt.Text = DateTime.Now.ToString("yyyy-MM-dd HH:mm");
                section.status.Text = offer == null ? Ui.Text("無可用版本") :
                    newer ? Ui.Text("有新版本可供下載。") : Ui.Text("已是最新版本。");
            }
            catch (Exception error) { if (!IsDisposed) section.status.Text = Ui.Text("檢查失敗：") + error.Message; }
            finally { SetBusy(section, false, false); }
        }

        private async Task Install(Section section, bool isLexicon)
        {
            UpdateOffer offer = section.offer;
            if (offer == null) return;
            SetBusy(section, isLexicon, true);
            section.status.Text = Ui.Text("正在下載更新…");
            try
            {
                string installer = null;
                // a lexicon never has an offer: its tool installs as it checks
                IProgress<int> percent = new Progress<int>(delegate(int value)
                {
                    if (!IsDisposed) section.status.Text = Ui.Text("正在下載更新…") + " " + value + "%";
                });
                await Task.Run(delegate { installer = service.DownloadApp(offer, percent.Report); });
                if (IsDisposed) return;
                if (service.AlreadyInstalled(offer))
                {
                    section.offer = null;
                    section.status.Text = Ui.Text("已是最新版本。");
                    return;
                }
                UpdateService.InstallApp(installer, offer.Sha256);
                section.status.Text = Ui.Text("已開啟安裝器。");
            }
            catch (Exception error) { if (!IsDisposed) section.status.Text = Ui.Text("更新失敗：") + error.Message; }
            finally { SetBusy(section, isLexicon, false); }
        }

        internal void Save() { service.Configure(app.automatic.Checked, lexicon.automatic.Checked, beta.Checked); }
    }

    // What the background helper opens for an app update: nothing is downloaded until the
    // user agrees, and each step is reported until the window is closed.
    internal sealed class AppUpdatePrompt : Form
    {
        private readonly UpdateService service;
        private readonly UpdateOffer offer;
        private readonly Label message = new Label { AutoSize = true, MaximumSize = new Size(400, 0),
            Margin = new Padding(0, 0, 0, 14) };
        private readonly Label notesTitle = new Label { AutoSize = true, Margin = new Padding(0, 0, 0, 4),
            Font = new Font("Microsoft JhengHei UI", 9F, FontStyle.Bold) };
        private readonly TextBox notes = new TextBox { Multiline = true, ReadOnly = true, WordWrap = true,
            ScrollBars = ScrollBars.Vertical, Size = new Size(400, 160), Margin = new Padding(0, 0, 0, 14) };
        private readonly LinkLabel notesLink = new LinkLabel { AutoSize = true, Margin = new Padding(0, 0, 0, 14) };
        private readonly ProgressBar progress = new ProgressBar { Style = ProgressBarStyle.Marquee,
            Size = new Size(400, 16), Margin = new Padding(0, 0, 0, 14), Visible = false };
        private readonly Button install = PreferenceLayout.Button(Ui.Text("下載並安裝"));
        private readonly Button later = PreferenceLayout.Button(Ui.Text("稍後提醒"));
        private readonly Button skip = PreferenceLayout.Button(Ui.Text("略過這個版本"));
        private readonly Button close = PreferenceLayout.Button(Ui.Text("關閉"));

        internal AppUpdatePrompt(UpdateService service, UpdateOffer offer)
        {
            this.service = service;
            this.offer = offer;
            SuspendLayout();
            AutoScaleDimensions = new SizeF(96F, 96F);
            AutoScaleMode = AutoScaleMode.Dpi;
            Text = Ui.Text("千秋輸入法更新");
            Font = new Font("Microsoft JhengHei UI", 9F);
            Icon = PhraseEditorForm.LoadIcon("app.ico");
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = false;
            MinimizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;
            AutoSize = true;
            AutoSizeMode = AutoSizeMode.GrowAndShrink;
            Padding = new Padding(18, 16, 18, 12);
            message.Text = Ui.Text("千秋輸入法 ") + offer.Version + Ui.Text(" 已推出，目前使用的是 ") +
                service.AppReleaseVersion + Ui.Text("。") + "\n\n" +
                Ui.Text("要下載並安裝嗎？安裝時 Windows 會詢問是否允許變更。");
            FlowLayoutPanel buttons = new FlowLayoutPanel { AutoSize = true, WrapContents = false,
                FlowDirection = FlowDirection.RightToLeft, Anchor = AnchorStyles.Right, Margin = Padding.Empty };
            foreach (Button button in new[] { close, install, later, skip })
            {
                button.Margin = new Padding(8, 0, 0, 0);
                buttons.Controls.Add(button);
            }
            close.Visible = false;
            TableLayoutPanel layout = new TableLayoutPanel { AutoSize = true, ColumnCount = 1,
                Dock = DockStyle.Fill, Margin = Padding.Empty };
            layout.Controls.Add(message);
            notesTitle.Text = Ui.Text("更新內容");
            notes.Text = Ui.Text("正在載入更新內容…");
            notesLink.Text = Ui.Text("查看更新說明");
            notesLink.LinkClicked += delegate
            {
                try
                {
                    System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(offer.ReleaseUrl) {
                        UseShellExecute = true });
                }
                catch (Exception) { }
            };
            // Decide visibility up front so the buttons never move under the pointer.
            notesTitle.Visible = notes.Visible = offer.NotesUrl != null;
            notesLink.Visible = offer.ReleaseUrl != null;
            layout.Controls.Add(notesTitle);
            layout.Controls.Add(notes);
            layout.Controls.Add(notesLink);
            layout.Controls.Add(progress);
            layout.Controls.Add(buttons);
            Controls.Add(layout);
            install.Click += async delegate { await Install(); };
            later.Click += delegate { Close(); };
            skip.Click += delegate
            {
                Plist preferences = service.Preferences;
                preferences.SetString("SkippedAppVersion", offer.Version);
                preferences.Save();
                Close();
            };
            close.Click += delegate { Close(); };
            Shown += async delegate { await LoadNotes(); };
            AcceptButton = install;
            CancelButton = later;
            // The notes box is tabbable for keyboard reading, but focus still starts on the default action.
            ActiveControl = install;
            ResumeLayout(true);
        }

        // Fetched after the window is up so a slow CDN never delays or blocks the prompt.
        private async Task LoadNotes()
        {
            if (offer.NotesUrl == null) return;
            string text = await Task.Run(delegate { return service.FetchReleaseNotes(offer); });
            if (IsDisposed) return;
            notes.Text = text != null ? Ui.Text(text).Replace("\n", "\r\n") : Ui.Text("無法載入更新內容。");
            notes.Select(0, 0);
        }

        private async Task Install()
        {
            install.Visible = later.Visible = skip.Visible = false;
            progress.Visible = true;
            message.Text = Ui.Text("正在下載千秋輸入法 ") + offer.Version + "…";
            try
            {
                IProgress<int> percent = new Progress<int>(delegate(int value)
                {
                    if (IsDisposed) return;
                    progress.Style = ProgressBarStyle.Blocks;
                    progress.Value = value;
                    message.Text = Ui.Text("正在下載千秋輸入法 ") + offer.Version + "… " + value + "%";
                });
                string installer = await Task.Run(delegate { return service.DownloadApp(offer, percent.Report); });
                progress.Style = ProgressBarStyle.Marquee;
                int code = 0;
                if (!service.AlreadyInstalled(offer))
                {
                    message.Text = Ui.Text("正在安裝千秋輸入法 ") + offer.Version + "…";
                    System.Diagnostics.Process process = UpdateService.InstallApp(installer, offer.Sha256, null, true);
                    code = await Task.Run(delegate
                    {
                        using (process) { process.WaitForExit(); return process.ExitCode; }
                    });
                }
                // Setup elevates itself, so a declined UAC prompt ends it with 2 (cancelled before installing)
                message.Text = code == 0
                    ? Ui.Text("已更新至 ") + (service.InstalledVersion() ?? offer.Version) + Ui.Text("。開著的程式會在輸入閒置時自動載入新版。")
                    : code == 2 ? Ui.Text("已取消安裝。")
                    : Ui.Text("安裝沒有完成（代碼 ") + code + Ui.Text("）。");
            }
            catch (System.ComponentModel.Win32Exception error)
            {
                // 1223: the user declined the UAC prompt
                message.Text = error.NativeErrorCode == 1223 ? Ui.Text("已取消安裝。") : Ui.Text("更新失敗：") + error.Message;
            }
            catch (Exception error) { message.Text = Ui.Text("更新失敗：") + error.Message; }
            progress.Visible = false;
            close.Visible = true;
            AcceptButton = close;
            CancelButton = close;
            close.Focus();
        }
    }
}
