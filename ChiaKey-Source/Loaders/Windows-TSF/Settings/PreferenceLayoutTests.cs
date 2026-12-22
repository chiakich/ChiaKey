using System;
using System.Collections;
using System.Drawing;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Windows.Forms;

// Inspect the real controls without visible windows or saving user preferences.
// Separate processes prevent static choice lists from retaining another locale.
internal static class PreferenceLayoutTests
{
    private const BindingFlags Fields = BindingFlags.Instance | BindingFlags.NonPublic;

    [DllImport("user32.dll")]
    private static extern IntPtr SendMessage(IntPtr window, int message, IntPtr wParam, IntPtr lParam);

    // one notch down; a plain list shows whether this session's combo boxes react to the wheel at all
    private static void CheckWheel(ComboBox box)
    {
        const int WM_MOUSEWHEEL = 0x020A;
        IntPtr down = new IntPtr(-120 << 16);
        using (ComboBox plain = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList })
        {
            plain.Items.AddRange(new object[] { "a", "b", "c" });
            plain.SelectedIndex = 0;
            SendMessage(plain.Handle, WM_MOUSEWHEEL, down, IntPtr.Zero);
            if (plain.SelectedIndex == 0)
            {
                Console.WriteLine("Wheel check skipped: combo boxes ignore the wheel here");
                return;
            }
        }
        box.SelectedIndex = 0;
        SendMessage(box.Handle, WM_MOUSEWHEEL, down, IntPtr.Zero);
        if (box.SelectedIndex != 0) throw new Exception("The wheel changed a closed settings list");
    }

    private static void CheckWheel(NumericUpDown spin)
    {
        const int WM_MOUSEWHEEL = 0x020A;
        IntPtr down = new IntPtr(-120 << 16);
        using (NumericUpDown plain = new NumericUpDown { Minimum = 1, Maximum = 10, Value = 5 })
        {
            SendMessage(plain.Handle, WM_MOUSEWHEEL, down, IntPtr.Zero);
            if (plain.Value == 5)
            {
                Console.WriteLine("Wheel check skipped: spin boxes ignore the wheel here");
                return;
            }
        }
        decimal before = spin.Value;
        SendMessage(spin.Handle, WM_MOUSEWHEEL, down, IntPtr.Zero);
        if (spin.Value != before) throw new Exception("The wheel changed a settings spin box");
    }

    private static int Check(Control parent)
    {
        int count = 0;
        foreach (Control child in parent.Controls)
        {
            if (child.Text.Contains("狀態列") || child.Text.Contains("状态列") ||
                child.Text.ToLowerInvariant().Contains("status bar"))
                throw new Exception("Floating status option remains");
            ScrollableControl scroll = parent as ScrollableControl;
            if (child.Right > parent.ClientSize.Width + 2 && (scroll == null || !scroll.AutoScroll))
                throw new Exception("Overflow: " + child.GetType().Name + " " + child.Text +
                    " right=" + child.Right + " parent=" + parent.GetType().Name +
                    " width=" + parent.ClientSize.Width);
            count += Check(child);
            if (child is CheckBox || child is Label)
            {
                if (child.Height + 2 < child.GetPreferredSize(new Size(child.Width, 0)).Height)
                    throw new Exception("Clipped text: " + child.Text);
                count++;
            }
        }
        return count;
    }

    private static void CheckFit(MethodInfo fit, Rectangle saved, Rectangle expected, string what)
    {
        // the second screen stands to the left of the first
        Rectangle[] areas = { new Rectangle(0, 0, 1920, 1040), new Rectangle(-1280, 0, 1280, 984) };
        object actual = fit.Invoke(null, new object[] { saved, new Size(620, 480), areas, areas[0] });
        if (!expected.Equals(actual)) throw new Exception(what + ": got " + actual);
    }

    // the settings window opens where, and as large as, the user left it
    private static void CheckPlacement(Assembly assembly, Type type, string root)
    {
        MethodInfo fit = assembly.GetType("ChiaKey.Settings.WindowPlacement").GetMethod("Fit",
            BindingFlags.Static | BindingFlags.NonPublic);
        CheckFit(fit, new Rectangle(100, 50, 900, 950), new Rectangle(100, 50, 900, 950), "A visible window stays put");
        CheckFit(fit, new Rectangle(-1200, 20, 700, 700), new Rectangle(-1200, 20, 700, 700), "The second screen is kept");
        CheckFit(fit, new Rectangle(1700, 900, 800, 600), new Rectangle(1120, 440, 800, 600), "Moved back on screen");
        CheckFit(fit, new Rectangle(-1200, 20, 1200, 2000), new Rectangle(-1200, 0, 1200, 984), "Shrunk to the screen");
        CheckFit(fit, new Rectangle(10, 10, 50, 50), new Rectangle(10, 10, 620, 480), "Never below the minimum");
        CheckFit(fit, new Rectangle(4000, 100, 800, 600), new Rectangle(560, 220, 800, 600), "A screen that is gone");

        CheckFit(fit, new Rectangle(1913, 0, 974, 1039), new Rectangle(473, 0, 974, 1039), "Snapped on a screen that is gone");

        string preferences = Path.Combine(root, "Preferences");
        string file = Path.Combine(preferences, "SettingsWindow.plist");
        Rectangle area = Screen.PrimaryScreen.WorkingArea;
        Rectangle moved = Rectangle.Empty;
        ShowAndClose(type, root, delegate { });
        if (File.Exists(file)) throw new Exception("A window left alone must not be remembered");
        ShowAndClose(type, root, delegate(Form form)
        {
            moved = new Rectangle(area.Left + 12, area.Top + 8, form.MinimumSize.Width + 40, form.MinimumSize.Height + 60);
            form.Bounds = moved;
            // closing a minimized window keeps the place it would return to
            form.WindowState = FormWindowState.Minimized;
        });
        ShowAndClose(type, root, delegate(Form form)
        {
            CheckNear(form.Bounds, moved, "Reopened");
            // a window opened where it was left is remembered again when it moves
            moved.Offset(20, 10);
            form.Bounds = moved;
            CheckBox setting = (CheckBox)type.GetField("beep", Fields).GetValue(form);
            setting.Checked = !setting.Checked;
        });
        ShowAndClose(type, root, delegate(Form form) { CheckNear(form.Bounds, moved, "Reopened again"); });
        if (Directory.GetFiles(preferences).Length != 1)
            throw new Exception("Closing must not save settings that were not applied");

        // saved at 150%, opened at 200%: the size follows the scale, the position does not
        Type placement = assembly.GetType("ChiaKey.Settings.WindowPlacement");
        object store = Activator.CreateInstance(placement, new object[] { file });
        placement.GetMethod("Save").Invoke(store, new object[] { new Rectangle(area.Left, area.Top, 300, 240), 1.5F });
        CheckNear((Rectangle)placement.GetMethod("Load").Invoke(store, new object[] { new Size(1, 1), 2F }),
                  new Rectangle(area.Left, area.Top, 400, 320), "Another display scale");
        File.Delete(file);
        Console.WriteLine("PASS: window placement");
    }

    // rounding to 96 DPI and back may cost a pixel
    private static void CheckNear(Rectangle actual, Rectangle expected, string what)
    {
        if (actual.Location != expected.Location || Math.Abs(actual.Width - expected.Width) > 1 ||
            Math.Abs(actual.Height - expected.Height) > 1)
            throw new Exception(what + " at " + actual + " instead of " + expected);
    }

    // a real window, though an invisible one
    private static void ShowAndClose(Type type, string root, Action<Form> use)
    {
        using (Form form = (Form)Activator.CreateInstance(type, new object[] { root, 0 }))
        {
            form.Opacity = 0;
            form.ShowInTaskbar = false;
            form.Show();
            Application.DoEvents();
            use(form);
            form.Close();
        }
    }

    [STAThread]
    private static int Main(string[] args)
    {
        string temporary = Path.GetFullPath(Path.GetTempPath()).TrimEnd(Path.DirectorySeparatorChar);
        string root = Path.GetFullPath(Path.Combine(temporary, "ChiaKeyLayout-" + Guid.NewGuid().ToString("N")));
        try
        {
            Directory.CreateDirectory(root);
            Application.EnableVisualStyles();
            Assembly assembly = Assembly.LoadFrom(args[0]);
            assembly.GetType("ChiaKey.Settings.Ui").GetProperty("Language",
                BindingFlags.Static | BindingFlags.NonPublic).SetValue(null, args[1], null);
            Type type = assembly.GetType("ChiaKey.Settings.SettingsForm");
            Type tabType = assembly.GetType("ChiaKey.Settings.ToolbarItem");
            using (Control tab = (Control)Activator.CreateInstance(tabType, new object[] { "Test", null }))
            {
                int clicks = 0;
                tab.Click += delegate { clicks++; };
                MethodInfo keyDown = tabType.GetMethod("OnKeyDown", Fields);
                MethodInfo inputKey = tabType.GetMethod("IsInputKey", Fields);
                if (!(bool)inputKey.Invoke(tab, new object[] { Keys.Enter }))
                    throw new Exception("Toolbar Enter must not activate the form's default OK button");
                foreach (Keys key in new[] { Keys.Control | Keys.Space, Keys.Shift | Keys.Space })
                    keyDown.Invoke(tab, new object[] { new KeyEventArgs(key) });
                if (clicks != 0) throw new Exception("Toolbar must not consume modified Space");
                foreach (Keys key in new[] { Keys.Space, Keys.Enter })
                {
                    KeyEventArgs activation = new KeyEventArgs(key);
                    keyDown.Invoke(tab, new object[] { activation });
                    if (!activation.SuppressKeyPress) throw new Exception("Toolbar activation must suppress the character");
                }
                if (clicks != 2) throw new Exception("Toolbar keyboard activation failed");
            }
            CheckPlacement(assembly, type, root);
            var watch = System.Diagnostics.Stopwatch.StartNew();
            using (Form form = (Form)Activator.CreateInstance(type, new object[] { root, 0 }))
            {
                Console.WriteLine("Constructor ms: " + watch.ElapsedMilliseconds);
                foreach (string field in new[] { "tableMatchOne", "tableMatchMany" })
                {
                    TextBox wildcard = (TextBox)type.GetField(field, Fields).GetValue(form);
                    if (wildcard.MaxLength != 1 || wildcard.TextAlign != HorizontalAlignment.Center)
                        throw new Exception("Wildcard input must retain its single-character constraint");
                }
                // before the layout loop below disposes the pages holding them
                CheckWheel((ComboBox)type.GetField("reverseLookup", Fields).GetValue(form));
                CheckWheel((NumericUpDown)type.GetField("bufferSize", Fields).GetValue(form));
                IList panes = (IList)type.GetField("panes", Fields).GetValue(form);
                int count = 0;
                for (int i = 0; i < panes.Count; i++)
                {
                    // Updates have asynchronous network behavior, tested separately.
                    if (i == 7) continue;
                    Control page = (Control)panes[i];
                    // Detaching must retain the production font, not the default
                    // ambient font of a standalone WinForms control.
                    Font bodyFont = form.Font;
                    page.Font = bodyFont;
                    Label heading = (Label)((Control)page.Tag).Controls[0];
                    Font headingFont = heading.Font;
                    page.Parent.Controls.Remove(page);
                    page.Visible = true;
                    float previousScale = 1F;
                    foreach (float scale in new[] { 1F, 1.5F, 2F })
                    {
                        page.Scale(new SizeF(scale / previousScale, scale / previousScale));
                        previousScale = scale;
                        page.Font = new Font(bodyFont.FontFamily, bodyFont.Size * scale, bodyFont.Style);
                        heading.Font = new Font(headingFont.FontFamily, headingFont.Size * scale, headingFont.Style);
                        foreach (int width in new[] { 600, 720, 900 })
                        {
                            page.Size = new Size((int)(width * scale), (int)(430 * scale));
                            // Resizing cascades through the nested table layout panels.
                            // Do not invalidate every descendant's measurement cache.
                            page.PerformLayout();
                            count += Check(page);
                            if (((Panel)page).HorizontalScroll.Visible)
                                throw new Exception("Horizontal scrollbar on pane " + i + " " + width + " " + scale);
                        }
                    }
                    page.Dispose();
                }
                Console.WriteLine("PASS " + args[1] + ": eight pages, 100/150/200% scale, " +
                    "600/720/900px widths; " + count + " text checks");
            }
            return 0;
        }
        catch (Exception error) { Console.Error.WriteLine(error); return 1; }
        finally
        {
            if (Directory.Exists(root) && string.Equals(Path.GetDirectoryName(root), temporary,
                    StringComparison.OrdinalIgnoreCase) && Path.GetFileName(root).StartsWith("ChiaKeyLayout-"))
                Directory.Delete(root, true);
        }
    }
}
