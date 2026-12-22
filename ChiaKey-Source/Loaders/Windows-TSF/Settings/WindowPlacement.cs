using System;
using System.Drawing;
using System.IO;
using System.Windows.Forms;

namespace ChiaKey.Settings
{
    // Where the user left a window, kept in a plist of its own: closing the window
    // must not save settings that were never applied.
    internal sealed class WindowPlacement
    {
        private readonly string path;

        public WindowPlacement(string path) { this.path = path; }

        // The size is kept for 96 DPI, so it survives a change of display scale.
        public void Save(Rectangle bounds, float scale)
        {
            try
            {
                Plist plist = new Plist(path);
                plist.SetInt("Left", bounds.Left);
                plist.SetInt("Top", bounds.Top);
                plist.SetInt("Width", (int)Math.Round(bounds.Width / scale));
                plist.SetInt("Height", (int)Math.Round(bounds.Height / scale));
                plist.Save();
            }
            // only the convenience is lost; not worth a message while closing
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }

        // null when nothing usable was saved
        public Rectangle? Load(Size minimum, float scale)
        {
            Plist plist;
            try { plist = new Plist(path); }
            catch (IOException) { return null; }
            catch (UnauthorizedAccessException) { return null; }
            int width = plist.GetInt("Width", 0), height = plist.GetInt("Height", 0);
            int left = plist.GetInt("Left", int.MinValue), top = plist.GetInt("Top", int.MinValue);
            if (width <= 0 || height <= 0 || width > Limit || height > Limit ||
                Math.Abs((long)left) > Limit || Math.Abs((long)top) > Limit) return null;
            Rectangle[] areas = Array.ConvertAll(Screen.AllScreens, delegate(Screen screen) { return screen.WorkingArea; });
            return Fit(new Rectangle(left, top, (int)Math.Round(width * scale), (int)Math.Round(height * scale)),
                       minimum, areas, Screen.PrimaryScreen.WorkingArea);
        }

        private const int Limit = 100000;

        // Moved and shrunk to lie within the screen that shows most of it; once that
        // screen is gone, as large as it was in the centre of the primary one.
        internal static Rectangle Fit(Rectangle saved, Size minimum, Rectangle[] areas, Rectangle primary)
        {
            Rectangle best = primary;
            long most = 0;
            foreach (Rectangle area in areas)
            {
                Rectangle shown = Rectangle.Intersect(area, saved);
                // a window snapped to the next screen reaches a few pixels into this one
                if (shown.Width < 50 || shown.Height < 50) continue;
                long size = (long)shown.Width * shown.Height;
                if (size > most) { most = size; best = area; }
            }
            int width = Math.Min(Math.Max(saved.Width, minimum.Width), best.Width);
            int height = Math.Min(Math.Max(saved.Height, minimum.Height), best.Height);
            if (most == 0)
                return new Rectangle(best.Left + (best.Width - width) / 2, best.Top + (best.Height - height) / 2,
                                     width, height);
            return new Rectangle(Math.Max(best.Left, Math.Min(saved.Left, best.Right - width)),
                                 Math.Max(best.Top, Math.Min(saved.Top, best.Bottom - height)), width, height);
        }
    }
}
