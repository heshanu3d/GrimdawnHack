// gda_wpf_ui.cs — external WPF control panel for gda.wpf.*.dll.
// Compiled with the system csc.exe (referencing the WPF assemblies from the
// framework's WPF subdirectory) into gda.wpf.ui.dll, launched by the native
// CLR host. Same feature set as the WinForms flavor; the anchor strip and the
// DPS monitor stay on the in-game ImGui HUD.
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Threading;

namespace gda.ui
{
    static class Native
    {
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate int DInt();
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate int DInt1(int a);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate void DVoid1(int a);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate void DVoid2(int a, int b);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate void DVoid();
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate int DCoordGet(int idx, byte[] name, int nsz, out float x, out float y, out float z, byte[] cat, int csz);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate int DCatGet(int i, byte[] name, int nsz);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate void DTeleport(int idx);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate int DPos(out float x, out float y, out float z);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate int DArea(IntPtr buf, int n);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate int DAppendPos(byte[] cat, out int idx);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate int DAddCompleted(out float x, out float y, out float z);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate void DRename(int idx, byte[] name, int syncPos);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate int DHkGet(int i, byte[] name, int nsz, byte[] disp, int dsz);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate float DFloat();
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate void DSetHwnd(IntPtr h);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern IntPtr GetModuleHandleW(string name);
        [DllImport("kernel32.dll", CharSet = CharSet.Ansi)] static extern IntPtr GetProcAddress(IntPtr mod, string name);

        public static DInt CoordsCount, CatsCount, CurIdx, EngineOk, LootReady, HkCount, HkCapturing, PanelHotkey;
        public static DInt1 GetFlag, Loot;
        public static DCoordGet CoordGet;
        public static DCatGet CatGet;
        public static DTeleport Teleport;
        public static DPos Pos;
        public static DArea Area;
        public static DAppendPos AppendPos;
        public static DAddCompleted AddCompleted;
        public static DRename Rename;
        public static DVoid1 Delete, HkCapture;
        public static DVoid2 SetFlag, SetLoot;
        public static DVoid SettingsSave;
        public static DHkGet HkGet;
        public static DFloat SpeedMult;
        public static DSetHwnd SetPanelHwnd;

        static T Bind<T>(IntPtr mod, string name) where T : class
        {
            IntPtr p = GetProcAddress(mod, name);
            if (p == IntPtr.Zero) throw new EntryPointNotFoundException(name);
            return (T)(object)Marshal.GetDelegateForFunctionPointer(p, typeof(T));
        }

        public static void Init(string moduleName)
        {
            IntPtr mod = GetModuleHandleW(moduleName);
            if (mod == IntPtr.Zero) throw new DllNotFoundException(moduleName);
            CoordsCount = Bind<DInt>(mod, "gdaui_coords_count");
            CatsCount = Bind<DInt>(mod, "gdaui_cats_count");
            CurIdx = Bind<DInt>(mod, "gdaui_cur_idx");
            CoordGet = Bind<DCoordGet>(mod, "gdaui_coord_get");
            CatGet = Bind<DCatGet>(mod, "gdaui_cat_get");
            Teleport = Bind<DTeleport>(mod, "gdaui_teleport");
            Pos = Bind<DPos>(mod, "gdaui_pos");
            Area = Bind<DArea>(mod, "gdaui_area");
            EngineOk = Bind<DInt>(mod, "gdaui_engine_ok");
            AppendPos = Bind<DAppendPos>(mod, "gdaui_append_pos");
            AddCompleted = Bind<DAddCompleted>(mod, "gdaui_add_completed");
            Rename = Bind<DRename>(mod, "gdaui_rename");
            Delete = Bind<DVoid1>(mod, "gdaui_delete");
            GetFlag = Bind<DInt1>(mod, "gdaui_get_flag");
            SetFlag = Bind<DVoid2>(mod, "gdaui_set_flag");
            Loot = Bind<DInt1>(mod, "gdaui_loot");
            SetLoot = Bind<DVoid2>(mod, "gdaui_set_loot");
            LootReady = Bind<DInt>(mod, "gdaui_loot_ready");
            HkCount = Bind<DInt>(mod, "gdaui_hk_count");
            HkGet = Bind<DHkGet>(mod, "gdaui_hk_get");
            HkCapture = Bind<DVoid1>(mod, "gdaui_hk_capture");
            HkCapturing = Bind<DInt>(mod, "gdaui_hk_capturing");
            SpeedMult = Bind<DFloat>(mod, "gdaui_speed_mult");
            SettingsSave = Bind<DVoid>(mod, "gdaui_settings_save");
            PanelHotkey = Bind<DInt>(mod, "gdaui_panel_hotkey_pressed");
            SetPanelHwnd = Bind<DSetHwnd>(mod, "gdaui_set_panel_hwnd");
        }

        public static string Utf8(byte[] b)
        {
            int n = Array.IndexOf(b, (byte)0);
            return Encoding.UTF8.GetString(b, 0, n < 0 ? b.Length : n);
        }
        public static byte[] Utf8Bytes(string s)
        {
            byte[] body = Encoding.UTF8.GetBytes(s);
            byte[] r = new byte[body.Length + 1];
            Array.Copy(body, 0, r, 0, body.Length);
            return r;
        }
        public static string AreaName()
        {
            IntPtr buf = Marshal.AllocHGlobal(512);
            try
            {
                if (Area(buf, 256) == 0) return null;
                return Marshal.PtrToStringUni(buf);
            }
            finally { Marshal.FreeHGlobal(buf); }
        }
    }

    public class Entry
    {
        public static int Launch(string nativeModuleName)
        {
            Thread t = new Thread((object o) =>
            {
                try
                {
                    Native.Init((string)o);
                    var win = new MainWindow { Left = 60, Top = 60 };
                    /* hidden until the F1 hotkey (polled in OnTimer) */
                    win.Closed += (s, e) => win.Dispatcher.InvokeShutdown();
                    Dispatcher.Run();
                }
                catch (Exception ex)
                {
                    MessageBox.Show("gda wpf UI failed: " + ex.Message);
                }
            });
            t.SetApartmentState(ApartmentState.STA);
            t.IsBackground = true;
            t.Start(nativeModuleName);
            return 0;
        }
    }

    class MainWindow : Window
    {
        readonly List<int> map = new List<int>();
        TextBlock info, status;
        ListBox catList, coordList;
        TextBox nameBox;
        CheckBox god, cd, craft, beep, clickThrough;
        readonly CheckBox[] loot = new CheckBox[8];
        readonly TextBlock[] hkName = new TextBlock[16];
        readonly TextBlock[] hkDisp = new TextBlock[16];
        bool syncing;
        int selIdx = -1;

        static readonly string[] LootLabels =
        {
            "启用自动拾取（半径 3 米）", "文献", "蓝图", "组件/遗物",
            "金币/药水等", "任务物品", "稀有/史诗/传奇装备", "装备使用游戏拾取过滤器"
        };

        public MainWindow()
        {
            Title = "gda 控制台（WPF）";
            Width = 760; Height = 660;
            ResizeMode = ResizeMode.CanMinimize;
            Topmost = true;
            Content = BuildRoot();
            Loaded += (s, e) =>
            {
                var helper = new System.Windows.Interop.WindowInteropHelper(this);
                Native.SetPanelHwnd(helper.Handle);
            };
            Closing += (s, e) => { e.Cancel = true; Hide(); };

            var timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(100) };
            timer.Tick += (s, e) => OnTimer();
            timer.Start();
            RefreshLists(null, -1);
            OnTimer();
        }

        TabControl BuildRoot()
        {
            var tabs = new TabControl();
            tabs.Items.Add(new TabItem { Header = "传送点", Content = BuildTeleportPage() });
            tabs.Items.Add(new TabItem { Header = "高级功能", Content = BuildAdvancedPage() });
            tabs.Items.Add(new TabItem { Header = "设置", Content = BuildSettingsPage() });
            return tabs;
        }

        object BuildTeleportPage()
        {
            var root = new Grid();
            root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(28) });
            root.RowDefinitions.Add(new RowDefinition());
            root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });

            info = new TextBlock { Text = "等待角色载入…", Foreground = Brushes.RoyalBlue, Margin = new Thickness(12, 6, 0, 0) };
            Grid.SetRow(info, 0);
            root.Children.Add(info);

            var panes = new Grid();
            panes.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(200) });
            panes.ColumnDefinitions.Add(new ColumnDefinition());
            Grid.SetRow(panes, 1);

            catList = new ListBox { Margin = new Thickness(12, 4, 4, 4) };
            coordList = new ListBox { Margin = new Thickness(4, 4, 12, 4) };
            Grid.SetColumn(catList, 0);
            Grid.SetColumn(coordList, 1);
            panes.Children.Add(catList);
            panes.Children.Add(coordList);
            root.Children.Add(panes);

            catList.SelectionChanged += (s, e) => FillCoords();
            coordList.SelectionChanged += (s, e) =>
            {
                int sel = coordList.SelectedIndex;
                if (sel >= 0 && sel < map.Count)
                {
                    selIdx = map[sel];
                    byte[] nb = new byte[96];
                    float x, y, z; byte[] cb = new byte[64];
                    if (Native.CoordGet(selIdx, nb, nb.Length, out x, out y, out z, cb, cb.Length) != 0)
                        nameBox.Text = Native.Utf8(nb);
                }
            };
            coordList.MouseDoubleClick += (s, e) => DoTeleport();

            var row1 = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(12, 8, 0, 0) };
            Grid.SetRow(row1, 2);
            var tp = new Button
            {
                Content = "传  送", Width = 180, Height = 50,
                Background = new SolidColorBrush(Color.FromRgb(135, 206, 235)),
                FontSize = 18, FontWeight = FontWeights.Bold
            };
            tp.Click += (s, e) => DoTeleport();
            row1.Children.Add(tp);
            root.Children.Add(row1);

            var row2 = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(12, 10, 0, 6) };
            Grid.SetRow(row2, 3);
            var add = new Button { Content = "添加当前位置", Width = 120, Height = 30, Margin = new Thickness(0, 0, 10, 0) };
            add.Click += (s, e) => DoAddPosition();
            row2.Children.Add(add);

            nameBox = new TextBox { Width = 260, Height = 26, Margin = new Thickness(0, 0, 10, 0), VerticalContentAlignment = VerticalAlignment.Center };
            row2.Children.Add(nameBox);

            var edit = new Button { Content = "Edit", Width = 64, Height = 30, Margin = new Thickness(0, 0, 10, 0) };
            edit.Click += (s, e) =>
            {
                if (selIdx < 0) return;
                Native.Rename(selIdx, Native.Utf8Bytes(nameBox.Text), 1);
                RefreshLists(null, selIdx);   /* keep the edited entry selected */
            };
            row2.Children.Add(edit);

            var reload = new Button { Content = "重载", Width = 60, Height = 30, Margin = new Thickness(0, 0, 10, 0) };
            reload.Click += (s, e) => RefreshLists(null, -1);
            row2.Children.Add(reload);

            var del = new Button { Content = "删除选中", Width = 90, Height = 30 };
            del.Click += (s, e) => DoDeleteSelected();
            row2.Children.Add(del);

            status = new TextBlock { Text = "-", Foreground = Brushes.DimGray, Margin = new Thickness(2, 4, 0, 0) };
            row2.Children.Add(status);

            root.Children.Add(row2);
            return root;
        }

        void DoTeleport()
        {
            if (selIdx >= 0)
            {
                Native.Teleport(selIdx);
                Hide();
            }
        }

        object BuildAdvancedPage()
        {
            var root = new StackPanel { Margin = new Thickness(12) };

            var row = new StackPanel { Orientation = Orientation.Horizontal };
            god = MkCheck("无敌", () => Native.SetFlag(0, 0));
            cd = MkCheck("免冷却", () => Native.SetFlag(1, 0));
            craft = MkCheck("制造免材料", () => Native.SetFlag(2, 0));
            row.Children.Add(god); row.Children.Add(cd); row.Children.Add(craft);
            root.Children.Add(row);

            var row2 = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 8, 0, 0) };
            beep = MkCheck("传送提示音", () => { });
            beep.Checked += (s, e) => { if (!syncing) Native.SetFlag(3, 1); };
            beep.Unchecked += (s, e) => { if (!syncing) Native.SetFlag(3, 0); };
            clickThrough = MkCheck("透传点击事件", () => { });
            clickThrough.Checked += (s, e) => { if (!syncing) Native.SetFlag(4, 1); };
            clickThrough.Unchecked += (s, e) => { if (!syncing) Native.SetFlag(4, 0); };
            row2.Children.Add(beep); row2.Children.Add(clickThrough);
            root.Children.Add(row2);

            var grp = new GroupBox { Header = "自动拾取", Margin = new Thickness(0, 10, 0, 0), Height = 190 };
            var inner = new StackPanel { Margin = new Thickness(10, 4, 0, 0) };
            for (int i = 0; i < 8; i++)
            {
                int idx = i;
                loot[i] = MkCheck(LootLabels[i], () => { });
                loot[i].Checked += (s, e) => { if (!syncing) Native.SetLoot(idx, 1); };
                loot[i].Unchecked += (s, e) => { if (!syncing) Native.SetLoot(idx, 0); };
            }
            /* master switch on its own line; the 7 categories in two rows */
            inner.Children.Add(loot[0]);
            var catRow1 = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 8, 0, 0) };
            var catRow2 = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 8, 0, 0) };
            for (int i = 1; i < 8; i++)
            {
                var targetRow = i <= 5 ? catRow1 : catRow2;
                targetRow.Children.Add(loot[i]);
                targetRow.Children.Add(new Border { Width = 14 });
            }
            inner.Children.Add(catRow1);
            inner.Children.Add(catRow2);
            grp.Content = inner;
            root.Children.Add(grp);
            return root;
        }

        CheckBox MkCheck(string text, Action onClick)
        {
            var c = new CheckBox { Content = text, Margin = new Thickness(0, 0, 28, 0) };
            c.Click += (s, e) => onClick();
            return c;
        }

        object BuildSettingsPage()
        {
            var root = new StackPanel { Margin = new Thickness(12) };
            int n = Native.HkCount();
            var grid = new Grid();
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(210) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(230) });
            grid.ColumnDefinitions.Add(new ColumnDefinition());
            for (int i = 0; i < n && i < hkName.Length; i++)
            {
                grid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(32) });
                byte[] nb = new byte[128], db = new byte[64];
                Native.HkGet(i, nb, nb.Length, db, db.Length);
                hkName[i] = new TextBlock { Text = Native.Utf8(nb), VerticalAlignment = VerticalAlignment.Center };
                hkDisp[i] = new TextBlock { Text = Native.Utf8(db), VerticalAlignment = VerticalAlignment.Center, Foreground = Brushes.DimGray };
                var btn = new Button { Content = "修改", Width = 70, Tag = i };
                btn.Click += (s, e) => Native.HkCapture((int)((Button)s).Tag);
                Grid.SetRow(hkName[i], i); Grid.SetColumn(hkName[i], 0);
                Grid.SetRow(hkDisp[i], i); Grid.SetColumn(hkDisp[i], 1);
                Grid.SetRow(btn, i); Grid.SetColumn(btn, 2);
                grid.Children.Add(hkName[i]);
                grid.Children.Add(hkDisp[i]);
                grid.Children.Add(btn);
            }
            root.Children.Add(grid);

            root.Children.Add(new TextBlock
            {
                Text = string.Format("移速倍率(已屏蔽): {0:F2}", Native.SpeedMult()),
                Margin = new Thickness(0, 10, 0, 6)
            });
            var save = new Button { Content = "保存设置", Width = 110, Height = 28 };
            save.Click += (s, e) => { Native.SettingsSave(); RefreshHk(); };
            root.Children.Add(save);
            return root;
        }

        void RefreshHk()
        {
            int n = Native.HkCount();
            int cap = Native.HkCapturing();
            for (int i = 0; i < n && i < hkName.Length; i++)
            {
                byte[] nb = new byte[128], db = new byte[64];
                Native.HkGet(i, nb, nb.Length, db, db.Length);
                string d = Native.Utf8(db);
                hkDisp[i].Text = cap == i ? d + "  <-按新组合键(Esc取消)" : d;
            }
        }

        string SelectedCat()
        {
            int sel = catList.SelectedIndex;
            if (sel <= 0) return null;
            byte[] cb = new byte[64];
            if (Native.CatGet(sel - 1, cb, cb.Length) == 0) return null;
            return Native.Utf8(cb);
        }

        void DoAddPosition()
        {
            string cat = SelectedCat();
            int idx;
            if (Native.AppendPos(cat == null ? null : Native.Utf8Bytes(cat), out idx) == 0)
            {
                status.Text = "已请求坐标，等待游戏线程刷新…";
                return;
            }
            AfterAdd(idx);
        }

        void AfterAdd(int idx)
        {
            byte[] nb = new byte[96];
            byte[] cb = new byte[64];
            float x, y, z;
            string catName = null;
            if (Native.CoordGet(idx, nb, nb.Length, out x, out y, out z, cb, cb.Length) != 0)
                catName = Native.Utf8(cb);
            RefreshLists(catName, idx);
            System.Console.Beep(1400, 60);
        }

        void RefreshLists(string selectCat, int selectIdx)
        {
            int prevSel = catList.SelectedIndex;
            catList.Items.Clear();
            int total = Native.CoordsCount();
            catList.Items.Add(string.Format("全部 ({0})", total));
            int nc = Native.CatsCount();
            for (int i = 0; i < nc; i++)
            {
                byte[] cb = new byte[64];
                if (Native.CatGet(i, cb, cb.Length) != 0)
                    catList.Items.Add(Native.Utf8(cb));
            }
            int target = 0;
            if (selectCat != null)
            {
                for (int i = 1; i < catList.Items.Count; i++)
                    if ((string)catList.Items[i] == selectCat) { target = i; break; }
            }
            else if (prevSel > 0 && prevSel < catList.Items.Count)
            {
                target = prevSel;
            }
            catList.SelectedIndex = target;
            if (selectIdx >= 0)
            {
                for (int j = 0; j < map.Count; j++)
                    if (map[j] == selectIdx) { coordList.SelectedIndex = j; break; }
            }
        }

        /* position of globalIdx inside the current category view */
        int PosInCurrentList(int globalIdx)
        {
            string filter = SelectedCat();
            byte[] nb = new byte[96], cb = new byte[64];
            float x, y, z;
            int pos = 0;
            for (int i = 0; i < globalIdx && i < Native.CoordsCount(); i++)
                if (Native.CoordGet(i, nb, nb.Length, out x, out y, out z, cb, cb.Length) != 0 &&
                    (filter == null || Native.Utf8(cb) == filter)) pos++;
            return pos;
        }

        /* global index of the pos-th entry in the current view (-1 if none) */
        int EntryAtPosition(int pos)
        {
            string filter = SelectedCat();
            byte[] nb = new byte[96], cb = new byte[64];
            float x, y, z;
            int seen = 0;
            for (int i = 0; i < Native.CoordsCount(); i++)
                if (Native.CoordGet(i, nb, nb.Length, out x, out y, out z, cb, cb.Length) != 0 &&
                    (filter == null || Native.Utf8(cb) == filter))
                {
                    if (seen == pos) return i;
                    seen++;
                }
            return -1;
        }

        /* delete the selected entry, then select the next one in this group
         * (or the group's new last entry when the last one was deleted) */
        void DoDeleteSelected()
        {
            if (selIdx < 0) return;
            int pos = PosInCurrentList(selIdx);
            Native.Delete(selIdx);
            selIdx = -1;
            int nsel = EntryAtPosition(pos);
            if (nsel < 0) nsel = EntryAtPosition(pos - 1);
            RefreshLists(null, nsel);
        }

        void FillCoords()
        {
            coordList.Items.Clear();
            map.Clear();
            string filter = catList.SelectedIndex > 0 ? (string)catList.Items[catList.SelectedIndex] : null;
            int n = Native.CoordsCount();
            byte[] nb = new byte[96], cb = new byte[64];
            for (int i = 0; i < n; i++)
            {
                float x, y, z;
                if (Native.CoordGet(i, nb, nb.Length, out x, out y, out z, cb, cb.Length) == 0) continue;
                string cat = Native.Utf8(cb);
                if (filter != null && cat != filter) continue;
                coordList.Items.Add(string.Format("[{0}] {1}  ({2:F1}, {3:F1}, {4:F1})", i + 1, Native.Utf8(nb), x, y, z));
                map.Add(i);
            }
        }

        void OnTimer()
        {
            /* a game-thread add (F5 hotkey) may have completed */
            {
                float ax, ay, az;
                int nidx;
                string ac = SelectedCat();
                if (Native.AddCompleted(out ax, out ay, out az) != 0 &&
                    Native.AppendPos(ac == null ? null : Native.Utf8Bytes(ac), out nidx) != 0)
                    AfterAdd(nidx);
            }
            if (Native.PanelHotkey() != 0)
            {
                if (IsVisible) Hide();
                else { Topmost = true; Show(); Activate(); }
            }
            float x, y, z;
            string area = Native.AreaName();
            if (Native.Pos(out x, out y, out z) != 0)
                info.Text = area == null
                    ? string.Format("世界坐标 X {0:F1}  Y {1:F1}  Z {2:F1}（地图名暂不可用）", x, y, z)
                    : string.Format("地图 {0}   世界坐标 X {1:F1}  Y {2:F1}  Z {3:F1}", area, x, y, z);
            else
                info.Text = "等待角色载入…";

            syncing = true;
            god.IsChecked = Native.GetFlag(0) != 0;
            cd.IsChecked = Native.GetFlag(1) != 0;
            craft.IsChecked = Native.GetFlag(2) != 0;
            beep.IsChecked = Native.GetFlag(3) != 0;
            clickThrough.IsChecked = Native.GetFlag(4) != 0;
            for (int i = 0; i < 8; i++) loot[i].IsChecked = Native.Loot(i) != 0;
            syncing = false;

            RefreshHk();
            status.Text = Native.EngineOk() != 0 ? "坐标读取就绪（世界坐标）"
                        : "坐标读取不可用：Engine.dll 符号未解析（详见日志）";
        }
    }
}
