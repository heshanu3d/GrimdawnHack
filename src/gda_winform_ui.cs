// gda_winform_ui.cs — external WinForms control panel for gda.winform.*.dll.
// Compiled with the system csc.exe into an AnyCPU library (gda.winform.ui.dll)
// that the native DLL launches through the .NET Framework 4 CLR host. All
// game work goes through the gdaui_* exports; the anchor strip and the DPS
// monitor remain on the in-game ImGui HUD.
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace gda.ui
{
    static class Native
    {
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate int DInt();
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate int DInt1(int a);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate void DVoid1(int a);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate void DVoid2(int a, int b);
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
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate void DVoid();
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] public delegate void DSetHwnd(IntPtr h);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern IntPtr GetModuleHandleW(string name);
        [DllImport("kernel32.dll", CharSet = CharSet.Ansi)] static extern IntPtr GetProcAddress(IntPtr mod, string name);

        public static DInt CoordsCount, CatsCount, CurIdx, EngineOk, LootReady, HkCount, HkCapturing, PanelHotkey;
        public static DInt1 GetFlag, Loot;
        public static DVoid SettingsSave;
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
                    Application.EnableVisualStyles();
                    Application.Run(new MainForm());
                }
                catch (Exception ex)
                {
                    MessageBox.Show("gda winform UI failed: " + ex.Message);
                }
            });
            t.SetApartmentState(ApartmentState.STA);
            t.IsBackground = true;
            t.Start(nativeModuleName);
            return 0;
        }
    }

    class MainForm : Form
    {
        readonly List<int> map = new List<int>();
        Label info, status;
        ListBox catList, coordList;
        TextBox nameBox;
        CheckBox god, cd, craft, beep, clickThrough;
        readonly CheckBox[] loot = new CheckBox[8];
        readonly Label[] hkName = new Label[16];
        readonly Label[] hkDisp = new Label[16];
        bool syncing;
        int selIdx = -1;

        bool startHidden = true;

        /* Application.Run(form) force-shows the form; swallow that first
         * show so the panel stays hidden until the F1 hotkey */
        protected override void SetVisibleCore(bool value)
        {
            if (startHidden && value)
            {
                value = false;
                startHidden = false;
                CreateControl();
            }
            base.SetVisibleCore(value);
        }

        static readonly string[] LootLabels =
        {
            "启用自动拾取（半径 3 米）", "文献", "蓝图", "组件/遗物",
            "金币/药水等", "任务物品", "稀有/史诗/传奇装备", "装备使用游戏拾取过滤器"
        };

        public MainForm()
        {
            Text = "gda 控制台（WinForms）";
            FormBorderStyle = FormBorderStyle.FixedSingle;
            MaximizeBox = false;
            TopMost = true;
            StartPosition = FormStartPosition.Manual;
            Location = new Point(60, 60);
            ClientSize = new Size(740, 640);
            HandleCreated += (s, e) => Native.SetPanelHwnd(Handle);
            FormClosing += (s, e) => { e.Cancel = true; Hide(); };

            var tabs = new TabControl { Dock = DockStyle.Fill };
            tabs.TabPages.Add(BuildTeleportPage());
            tabs.TabPages.Add(BuildAdvancedPage());
            tabs.TabPages.Add(BuildSettingsPage());
            Controls.Add(tabs);

            var timer = new System.Windows.Forms.Timer { Interval = 100 };
            timer.Tick += (s, e) => OnTimer();
            timer.Start();
            RefreshLists(null, -1);
            OnTimer();
        }

        TabPage BuildTeleportPage()
        {
            var page = new TabPage("传送点");
            info = new Label { Location = new Point(12, 8), AutoSize = true, ForeColor = Color.RoyalBlue, Text = "等待角色载入…" };
            page.Controls.Add(info);

            catList = new ListBox { Location = new Point(12, 32), Size = new Size(190, 380) };
            coordList = new ListBox { Location = new Point(210, 32), Size = new Size(510, 380) };
            catList.SelectedIndexChanged += (s, e) => FillCoords();
            coordList.SelectedIndexChanged += (s, e) =>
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
            coordList.DoubleClick += (s, e) => DoTeleport();
            page.Controls.Add(catList);
            page.Controls.Add(coordList);

            var tp = new Button { Text = "传  送", Location = new Point(12, 424), Size = new Size(180, 50),
                                  BackColor = Color.SkyBlue, FlatStyle = FlatStyle.Flat, Font = new Font(Font, FontStyle.Bold) };
            tp.Click += (s, e) => DoTeleport();
            page.Controls.Add(tp);

            var add = new Button { Text = "添加当前位置", Location = new Point(210, 432), Size = new Size(120, 32) };
            add.Click += (s, e) => DoAddPosition();
            page.Controls.Add(add);

            nameBox = new TextBox { Location = new Point(340, 436), Size = new Size(260, 24) };
            page.Controls.Add(nameBox);

            var edit = new Button { Text = "Edit", Location = new Point(608, 432), Size = new Size(60, 32) };
            edit.Click += (s, e) =>
            {
                if (selIdx < 0) return;
                Native.Rename(selIdx, Native.Utf8Bytes(nameBox.Text), 1);
                RefreshLists(null, selIdx);   /* keep the edited entry selected */
            };
            page.Controls.Add(edit);

            var reload = new Button { Text = "重载", Location = new Point(674, 432), Size = new Size(50, 32) };
            reload.Click += (s, e) => RefreshLists(null, -1);
            page.Controls.Add(reload);

            var del = new Button { Text = "删除选中", Location = new Point(560, 470), Size = new Size(110, 28) };
            del.Click += (s, e) => DoDeleteSelected();
            page.Controls.Add(del);

            status = new Label { Location = new Point(12, 474), AutoSize = true, ForeColor = Color.DimGray, Text = "-" };
            page.Controls.Add(status);
            return page;
        }

        void DoTeleport()
        {
            if (selIdx >= 0)
            {
                Native.Teleport(selIdx);
                Hide();
            }
        }

        TabPage BuildAdvancedPage()
        {
            var page = new TabPage("高级功能");
            god = MkCheck("无敌", new Point(20, 20), (s, e) => Native.SetFlag(0, 0));
            cd = MkCheck("免冷却", new Point(240, 20), (s, e) => Native.SetFlag(1, 0));
            craft = MkCheck("制造免材料", new Point(460, 20), (s, e) => Native.SetFlag(2, 0));
            beep = MkCheck("传送提示音", new Point(20, 56), (s, e) => Native.SetFlag(3, beep.Checked ? 1 : 0));
            clickThrough = MkCheck("透传点击事件", new Point(240, 56), (s, e) => Native.SetFlag(4, clickThrough.Checked ? 1 : 0));
            page.Controls.Add(god); page.Controls.Add(cd); page.Controls.Add(craft);
            page.Controls.Add(beep); page.Controls.Add(clickThrough);

            var grp = new GroupBox { Text = "自动拾取", Location = new Point(14, 96), Size = new Size(700, 180) };
            for (int i = 0; i < 8; i++)
            {
                var pos = new Point(24 + (i == 0 ? 0 : (i - 1) % 5 * 136), 32 + (i == 0 ? 0 : 28 + (i - 1) / 5 * 32));
                loot[i] = new CheckBox { Text = LootLabels[i], Location = pos, AutoSize = true };
                int idx = i;
                loot[i].CheckedChanged += (s, e) => { if (!syncing) Native.SetLoot(idx, loot[idx].Checked ? 1 : 0); };
                grp.Controls.Add(loot[i]);
            }
            page.Controls.Add(grp);
            return page;
        }

        CheckBox MkCheck(string text, Point p, EventHandler h)
        {
            var c = new CheckBox { Text = text, Location = p, AutoSize = true };
            c.CheckedChanged += h;
            return c;
        }

        TabPage BuildSettingsPage()
        {
            var page = new TabPage("设置");
            int n = Native.HkCount();
            for (int i = 0; i < n && i < hkName.Length; i++)
            {
                byte[] nb = new byte[128], db = new byte[64];
                Native.HkGet(i, nb, nb.Length, db, db.Length);
                hkName[i] = new Label { Text = Native.Utf8(nb), Location = new Point(20, 18 + i * 34), AutoSize = true };
                hkDisp[i] = new Label { Text = Native.Utf8(db), Location = new Point(220, 18 + i * 34), AutoSize = true, ForeColor = Color.DimGray, BorderStyle = BorderStyle.FixedSingle, Size = new Size(210, 22) };
                var btn = new Button { Text = "修改", Location = new Point(450, 14 + i * 34), Size = new Size(70, 26), Tag = i };
                btn.Click += (s, e) => Native.HkCapture((int)((Button)s).Tag);
                page.Controls.Add(hkName[i]);
                page.Controls.Add(hkDisp[i]);
                page.Controls.Add(btn);
            }
            var lm = new Label { Text = string.Format("移速倍率(已屏蔽): {0:F2}", Native.SpeedMult()), Location = new Point(20, 18 + n * 34 + 8), AutoSize = true };
            page.Controls.Add(lm);
            var save = new Button { Text = "保存设置", Location = new Point(450, 14 + n * 34 + 4), Size = new Size(100, 28) };
            save.Click += (s, e) => { Native.SettingsSave(); RefreshHk(); };
            page.Controls.Add(save);
            return page;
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

        /* name of the selected category, or null when "全部" is selected */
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

        /* refresh and either keep the current category (selectCat == null) or
         * switch to selectCat, then optionally select one global entry */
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
                if (Visible) Hide();
                else { TopMost = true; Show(); Activate(); }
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
            god.Checked = Native.GetFlag(0) != 0;
            cd.Checked = Native.GetFlag(1) != 0;
            craft.Checked = Native.GetFlag(2) != 0;
            beep.Checked = Native.GetFlag(3) != 0;
            clickThrough.Checked = Native.GetFlag(4) != 0;
            for (int i = 0; i < 8; i++) loot[i].Checked = Native.Loot(i) != 0;
            syncing = false;

            RefreshHk();
            status.Text = Native.EngineOk() != 0 ? "坐标读取就绪（世界坐标）"
                        : "坐标读取不可用：Engine.dll 符号未解析（详见日志）";
        }
    }
}
