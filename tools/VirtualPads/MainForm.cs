// The window: the list of virtual pads, the buttons that add, unplug and remove them, the keys to press on
// them and a record of what happened. All work on the pads happens on this thread; commands that arrive from
// another start of the program are brought over to it.
using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;

namespace VirtualPads;

internal sealed class MainForm : Form
{
    const string DriverPage = "https://github.com/nefarius/ViGEmBus/releases";
    const string KeyBoxTitle = "按键（先在上面的列表里选中手柄）";
    const int ReplugPause = 1000;

    // Column titles and widths (at 100% scaling); the last column takes the rest of the width.
    static readonly (string Title, int Width)[] Columns =
    [
        ("手柄", 80), ("状态", 80), ("XInput 位置", 100), ("震动（大 / 小）", 120), ("上次震动", 170), ("收到命令", 90), ("按住的键", 150),
    ];

    static readonly Color RumbleColor = Color.FromArgb(255, 232, 184);
    static readonly Color HeldColor = Color.FromArgb(255, 205, 110);

    readonly bool background;
    readonly PadManager pads = new();
    readonly Commands commands;
    readonly System.Windows.Forms.Timer timer = new() { Interval = 100 };
    ControlServer? server;

    readonly TableLayoutPanel notice;
    readonly Label noticeText;
    readonly LinkLabel driverLink;
    readonly Button retryButton;
    readonly NumericUpDown count;
    readonly Button addButton, unplugButton, plugButton, replugButton, removeButton, removeAllButton, releaseAllButton;
    readonly PadList list;
    readonly GroupBox keyBox;
    readonly Dictionary<PadButton, Button> keys = [];
    readonly List<QuietButton> barButtons = [];
    readonly QuietCheckBox hold, stayBack;
    readonly TextBox log;
    readonly ToolStripStatusLabel status;

    long seenLog;
    bool syncing, closing;
    PadButton? mouseKey;               // the key the mouse is holding down right now ...
    List<VirtualPad> mousePads = [];   // ... and the pads it is held on

    public MainForm(bool background)
    {
        this.background = background;
        commands = new Commands(pads, ShowWindow, () => BeginInvoke(Close));

        SuspendLayout();
        Text = "虚拟手柄 VirtualPads";
        Font = SystemFonts.MessageBoxFont ?? Font;
        AutoScaleDimensions = new SizeF(96F, 96F);
        AutoScaleMode = AutoScaleMode.Dpi;
        ClientSize = new Size(880, 600);
        MinimumSize = new Size(680, 480);
        StartPosition = FormStartPosition.CenterScreen;
        using (Stream? icon = typeof(MainForm).Assembly.GetManifestResourceStream("app.ico"))
        {
            if (icon != null) Icon = new Icon(icon);
        }

        var root = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 5, Padding = new Padding(8, 8, 8, 4) };
        root.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        root.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        root.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        root.RowStyles.Add(new RowStyle(SizeType.Percent, 56));
        root.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        root.RowStyles.Add(new RowStyle(SizeType.Percent, 44));

        // shown only while the driver cannot be used: what is wrong (the text wraps), where to get the driver, try again
        notice = new TableLayoutPanel
        {
            AutoSize = true, Dock = DockStyle.Fill, Visible = false, ColumnCount = 3, RowCount = 1,
            BackColor = Color.FromArgb(255, 244, 206), ForeColor = Color.Black, Padding = new Padding(8, 6, 8, 6), Margin = new Padding(0, 0, 0, 8),
        };
        notice.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        notice.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        notice.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        noticeText = new Label { AutoSize = true, Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft, Margin = new Padding(0, 0, 12, 0) };
        driverLink = new LinkLabel { Text = "打开驱动的下载页面", AutoSize = true, Anchor = AnchorStyles.Left, Margin = new Padding(0, 0, 12, 0) };
        driverLink.LinkClicked += (_, _) => OpenPage(DriverPage);
        retryButton = BarButton("重试");
        retryButton.Margin = new Padding(0);
        retryButton.Click += (_, _) => { pads.ConnectDriver(); RefreshAll(); };
        notice.Controls.Add(noticeText, 0, 0);
        notice.Controls.Add(driverLink, 1, 0);
        notice.Controls.Add(retryButton, 2, 0);
        root.Controls.Add(notice, 0, 0);

        var bar = new FlowLayoutPanel { AutoSize = true, Dock = DockStyle.Fill, Margin = new Padding(0, 0, 0, 8) };
        count = new NumericUpDown { Minimum = 1, Maximum = PadManager.MaxPads, Value = 1, Width = 52, Anchor = AnchorStyles.Left, Margin = new Padding(0, 0, 6, 0) };
        addButton = BarButton("添加手柄");
        unplugButton = BarButton("拔出", 18);
        plugButton = BarButton("插入");
        replugButton = BarButton("重新插入");
        removeButton = BarButton("移除");
        removeAllButton = BarButton("全部移除", 18);
        addButton.Click += OnAdd;
        unplugButton.Click += (_, _) => Finish(commands.Unplug(SelectedPads()));
        plugButton.Click += (_, _) => Finish(commands.Plug(SelectedPads()));
        replugButton.Click += OnReplug;
        removeButton.Click += (_, _) => Finish(commands.Remove(SelectedPads()));
        removeAllButton.Click += (_, _) => Finish(commands.Remove(pads.Pads.ToList()));
        bar.Controls.Add(new Label { Text = "数量", AutoSize = true, Anchor = AnchorStyles.Left, Margin = new Padding(0, 0, 4, 0) });
        bar.Controls.AddRange([count, addButton, unplugButton, plugButton, replugButton, removeButton, removeAllButton]);
        root.Controls.Add(bar, 0, 1);

        list = new PadList { Dock = DockStyle.Fill, Margin = new Padding(0, 0, 0, 8) };
        foreach ((string title, int width) in Columns) list.Columns.Add(title, width);
        list.SelectedIndexChanged += (_, _) => { if (!syncing) UpdateControls(); };
        list.ClientSizeChanged += (_, _) => FillLastColumn();
        list.KeyDown += OnListKey;
        root.Controls.Add(list, 0, 2);

        keyBox = new GroupBox
        {
            Text = KeyBoxTitle, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, Dock = DockStyle.Fill,
            Padding = new Padding(8, 4, 8, 4), Margin = new Padding(0, 0, 0, 8),
        };
        var keyRows = new TableLayoutPanel { AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 3 };
        keyRows.Controls.Add(KeyRow([PadButton.Up, PadButton.Down, PadButton.Left, PadButton.Right], [PadButton.A, PadButton.B, PadButton.X, PadButton.Y], [PadButton.LS, PadButton.RS]), 0, 0);
        keyRows.Controls.Add(KeyRow([PadButton.LB, PadButton.RB, PadButton.LT, PadButton.RT], [PadButton.Back, PadButton.Start, PadButton.Guide]), 0, 1);
        var options = new FlowLayoutPanel { AutoSize = true, WrapContents = false, Margin = new Padding(0, 4, 0, 0) };
        hold = new QuietCheckBox { Text = "按住（点一下按住，再点一下松开）", AutoSize = true, Anchor = AnchorStyles.Left, Margin = new Padding(0, 0, 10, 0) };
        releaseAllButton = BarButton("全部松开");
        releaseAllButton.Click += (_, _) => { foreach (VirtualPad pad in pads.Pads) pads.ReleaseAll(pad); RefreshAll(); };
        stayBack = new QuietCheckBox { Text = "置顶，点这个窗口时不抢游戏的焦点", AutoSize = true, Anchor = AnchorStyles.Left, Margin = new Padding(18, 0, 0, 0) };
        stayBack.CheckedChanged += (_, _) => ApplyStayBack();
        options.Controls.AddRange([hold, releaseAllButton, stayBack]);
        keyRows.Controls.Add(options, 0, 2);
        keyBox.Controls.Add(keyRows);
        root.Controls.Add(keyBox, 0, 3);

        log = new TextBox
        {
            Multiline = true, ReadOnly = true, WordWrap = false, ScrollBars = ScrollBars.Vertical, Dock = DockStyle.Fill,
            BackColor = SystemColors.Window, Margin = new Padding(0), TabStop = false,
        };
        root.Controls.Add(log, 0, 4);

        var strip = new StatusStrip();
        status = new ToolStripStatusLabel { Spring = true, TextAlign = ContentAlignment.MiddleLeft };
        var clear = new ToolStripStatusLabel { Text = "清空记录", IsLink = true };
        clear.Click += (_, _) => { pads.Log.Clear(); log.Clear(); };
        strip.Items.AddRange([status, clear]);

        // the filling panel first, then the strip: docking works from the back of this list
        Controls.Add(root);
        Controls.Add(strip);
        ResumeLayout(false);
        PerformLayout();

        timer.Tick += (_, _) => RefreshAll();
    }

    // Opened by a command: show the window without taking the focus from whatever the person is doing.
    protected override bool ShowWithoutActivation => background;

    protected override void OnLoad(EventArgs e)
    {
        base.OnLoad(e);
        SizeColumns();
        pads.ConnectDriver();
        server = new ControlServer(RunCommand);
        server.Start();
        timer.Start();
        RefreshAll();
    }

    protected override void OnDpiChanged(DpiChangedEventArgs e)
    {
        base.OnDpiChanged(e);
        SizeColumns();
    }

    protected override void OnFormClosing(FormClosingEventArgs e)
    {
        base.OnFormClosing(e);
        if (e.Cancel) return;
        closing = true;
        timer.Stop();
        server?.Dispose();
        pads.Dispose();
    }

    // "Stay back": the window floats above the game, and a click inside it does its work without making it
    // the active window, so the game stays in front and goes on reading the pads. Three things together do
    // that: the style below tells Windows not to bring the window forward on a click, WndProc refuses the
    // activation itself, and the buttons and the list stop taking the keyboard focus (ApplyStayBack) -
    // taking the focus would activate the window all the same.
    protected override CreateParams CreateParams
    {
        get
        {
            const int NoActivateStyle = 0x08000000, AppWindowStyle = 0x00040000;
            CreateParams p = base.CreateParams;
            // the second style keeps the taskbar button, which a window with the first one loses
            if (stayBack is { Checked: true }) p.ExStyle |= NoActivateStyle | AppWindowStyle;
            return p;
        }
    }

    protected override void WndProc(ref Message m)
    {
        const int MouseActivate = 0x0021, NoActivate = 3, HitClient = 1, NonClientLeftDown = 0x00A1;
        if (stayBack is { Checked: true })
        {
            if (m.Msg == MouseActivate && (m.LParam.ToInt64() & 0xFFFF) == HitClient)
            {
                m.Result = NoActivate;
                return;
            }
            // A click on the title bar or the border does activate the window, as usual: that is how it is
            // moved and sized, and the way to type into it again without leaving the mode.
            if (m.Msg == NonClientLeftDown) SetForegroundWindow(Handle);
        }
        base.WndProc(ref m);
    }

    [DllImport("user32.dll")]
    static extern bool SetForegroundWindow(IntPtr window);

    // A command from another start of the program; called on a pool thread, answered from the window's thread.
    Task<CommandResult> RunCommand(string[] args)
    {
        var done = new TaskCompletionSource<CommandResult>(TaskCreationOptions.RunContinuationsAsynchronously);
        try
        {
            BeginInvoke(new Action(async () =>
            {
                try
                {
                    done.TrySetResult(await commands.Execute(args));
                }
                catch (Exception ex)
                {
                    done.TrySetResult(CommandResult.Fail(ex.Message));
                }
                RefreshAll();
            }));
        }
        catch (InvalidOperationException)
        {
            done.TrySetResult(CommandResult.Fail("VirtualPads 的窗口正在关闭。"));
        }
        return done.Task;
    }

    void ShowWindow()
    {
        if (WindowState == FormWindowState.Minimized) WindowState = FormWindowState.Normal;
        Activate();
    }

    void ApplyStayBack()
    {
        bool on = stayBack.Checked;
        TopMost = on;
        UpdateStyles();
        list.StayBack = on;
        foreach (QuietButton button in barButtons) button.TakesFocus = !on;
        hold.TakesFocus = !on;
        stayBack.TakesFocus = !on;
    }

    async void OnAdd(object? sender, EventArgs e)
    {
        var added = new List<VirtualPad>();
        CommandResult result = await commands.Add((int)count.Value, 0, added);
        RefreshAll();
        // the new pads become the selection, ready for the keys below
        if (added.Count > 0) SelectPads(added);
        Finish(result);
    }

    async void OnReplug(object? sender, EventArgs e)
    {
        List<VirtualPad> chosen = SelectedPads();
        if (chosen.Count == 0) return;
        Task<CommandResult> work = commands.Replug(chosen, ReplugPause);
        RefreshAll();
        Finish(await work);
    }

    void OnListKey(object? sender, KeyEventArgs e)
    {
        if (e.Control && e.KeyCode == Keys.A)
        {
            SelectPads(pads.Pads);
            e.Handled = true;
        }
        else if (e.KeyCode == Keys.Delete && list.SelectedItems.Count > 0)
        {
            Finish(commands.Remove(SelectedPads()));
            e.Handled = true;
        }
    }

    // After something the person asked for with a button: show the new state, and the problem if there was one.
    void Finish(CommandResult result)
    {
        if (closing) return;
        RefreshAll();
        if (result.Code != 0) MessageBox.Show(this, result.Text, Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
    }

    List<VirtualPad> SelectedPads() => list.SelectedItems.Cast<ListViewItem>().Select(item => (VirtualPad)item.Tag!).ToList();

    void SelectPads(IEnumerable<VirtualPad> chosen)
    {
        var wanted = chosen.ToHashSet();
        syncing = true;
        ListViewItem? last = null;
        foreach (ListViewItem item in list.Items)
        {
            item.Selected = wanted.Contains((VirtualPad)item.Tag!);
            if (item.Selected) last = item;
        }
        syncing = false;
        if (last != null)
        {
            last.Focused = true;
            last.EnsureVisible();
        }
        UpdateControls();
    }

    // ---- the keys -------------------------------------------------------------------------------------

    FlowLayoutPanel KeyRow(params PadButton[][] groups)
    {
        var row = new FlowLayoutPanel { AutoSize = true, WrapContents = false, Margin = new Padding(0) };
        for (int g = 0; g < groups.Length; g++)
        {
            for (int i = 0; i < groups[g].Length; i++)
            {
                PadButton key = groups[g][i];
                var button = new QuietButton
                {
                    Text = PadManager.Name(key), Tag = key, TabStop = false, TakesFocus = false,
                    Size = new Size(key is PadButton.Back or PadButton.Start or PadButton.Guide ? 58 : 44, 28),
                    Margin = new Padding(g > 0 && i == 0 ? 18 : 0, 0, 4, 4),
                };
                button.MouseDown += OnKeyDown;
                button.MouseUp += (_, e) => { if (e.Button == MouseButtons.Left) ReleaseMouseKey(); };
                button.MouseCaptureChanged += (_, _) => ReleaseMouseKey();
                keys[key] = button;
                row.Controls.Add(button);
            }
        }
        return row;
    }

    // A key follows the mouse button: down while it is down. In "hold" mode a click switches the key instead.
    void OnKeyDown(object? sender, MouseEventArgs e)
    {
        if (e.Button != MouseButtons.Left || sender is not Button { Tag: PadButton key }) return;
        List<VirtualPad> targets = SelectedPads().Where(p => p.Plugged).ToList();
        if (targets.Count == 0) return;
        if (hold.Checked)
        {
            bool down = !targets.All(p => p.Held.Contains(key));
            foreach (VirtualPad pad in targets) pads.SetButton(pad, key, down);
        }
        else
        {
            mouseKey = key;
            mousePads = targets;
            foreach (VirtualPad pad in targets) pads.SetButton(pad, key, true);
        }
        RefreshAll();
    }

    void ReleaseMouseKey()
    {
        if (mouseKey is not PadButton key) return;
        mouseKey = null;
        foreach (VirtualPad pad in mousePads) pads.SetButton(pad, key, false);
        mousePads = [];
        RefreshAll();
    }

    // ---- showing the state ----------------------------------------------------------------------------

    void RefreshAll()
    {
        if (closing || IsDisposed) return;
        pads.RefreshSlots();
        SyncRows();
        FillLastColumn();   // the list's width changes when its scroll bar comes or goes
        UpdateControls();
        AppendLog();
    }

    void SyncRows()
    {
        IReadOnlyList<VirtualPad> current = pads.Pads;
        bool same = list.Items.Count == current.Count;
        for (int i = 0; same && i < current.Count; i++) same = ReferenceEquals(list.Items[i].Tag, current[i]);
        if (!same)
        {
            HashSet<VirtualPad> selected = SelectedPads().ToHashSet();
            syncing = true;
            list.BeginUpdate();
            list.Items.Clear();
            foreach (VirtualPad pad in current)
            {
                var item = new ListViewItem(Enumerable.Repeat("", Columns.Length).ToArray()) { Tag = pad };
                list.Items.Add(item);
                if (selected.Contains(pad)) item.Selected = true;
            }
            list.EndUpdate();
            syncing = false;
        }

        DateTime now = DateTime.Now;
        foreach (ListViewItem item in list.Items)
        {
            var pad = (VirtualPad)item.Tag!;
            RumbleState r = pad.Rumble;
            bool plugged = pad.Plugged;
            string[] cells =
            [
                $"手柄 {pad.Number}",
                plugged ? "已插入" : "已拔出",
                !plugged ? "" : pad.XInputSlot >= 0 ? (pad.XInputSlot + 1).ToString() : pad.SlotPending ? "…" : "无",
                plugged ? $"{r.Large} / {r.Small}" : "",
                r.LastAt == default ? "" : $"{r.LastLarge} / {r.LastSmall}　{r.LastAt:HH:mm:ss}",
                plugged ? r.Commands.ToString() : "",
                string.Join(" ", pad.Held.Select(PadManager.Name)),
            ];
            for (int i = 0; i < cells.Length; i++)
            {
                if (item.SubItems[i].Text != cells[i]) item.SubItems[i].Text = cells[i];
            }
            // lit while the pad vibrates, and a moment longer so that a short pulse can be seen
            bool lit = plugged && (r.Large != 0 || r.Small != 0 || (r.LastAt != default && (now - r.LastAt).TotalMilliseconds < 400));
            Color back = lit ? RumbleColor : SystemColors.Window;
            if (item.BackColor != back) item.BackColor = back;
            Color fore = plugged ? SystemColors.WindowText : SystemColors.GrayText;
            if (item.ForeColor != fore) item.ForeColor = fore;
        }
    }

    void UpdateControls()
    {
        List<VirtualPad> chosen = SelectedPads();
        List<VirtualPad> plugged = chosen.Where(p => p.Plugged).ToList();
        bool driver = pads.DriverProblem == null;

        addButton.Enabled = driver && pads.Pads.Count < PadManager.MaxPads;
        unplugButton.Enabled = plugged.Count > 0;
        plugButton.Enabled = driver && plugged.Count < chosen.Count;
        replugButton.Enabled = driver && chosen.Count > 0;
        removeButton.Enabled = chosen.Count > 0;
        removeAllButton.Enabled = pads.Pads.Count > 0;
        releaseAllButton.Enabled = pads.Pads.Any(p => p.Held.Count > 0);

        string title = chosen.Count == 0 ? KeyBoxTitle : $"按键（按在选中的手柄上：手柄 {string.Join("、", chosen.Select(p => p.Number))}）";
        if (keyBox.Text != title) keyBox.Text = title;
        foreach ((PadButton key, Button button) in keys)
        {
            button.Enabled = plugged.Count > 0;
            bool held = plugged.Any(p => p.Held.Contains(key));
            if (held && button.UseVisualStyleBackColor)
            {
                button.BackColor = HeldColor;
            }
            else if (!held && !button.UseVisualStyleBackColor)
            {
                button.BackColor = SystemColors.Control;
                button.UseVisualStyleBackColor = true;
            }
        }

        if (!driver)
        {
            string problem = $"{pads.DriverProblem}。{pads.DriverAdvice}";
            if (noticeText.Text != problem) noticeText.Text = problem;
            // a library that did not load stays that way until the program is started again
            driverLink.Visible = retryButton.Visible = !pads.DriverProblemLasts;
        }
        if (notice.Visible == driver) notice.Visible = !driver;
        int inPlace = pads.Pads.Count(p => p.Plugged);
        string text = !driver ? (pads.DriverProblemLasts ? "ViGEm 的库没有加载，不能创建虚拟手柄" : "ViGEmBus 驱动不可用，不能创建虚拟手柄")
            : pads.Pads.Count == 0 ? "ViGEmBus 驱动正常　·　点「添加手柄」创建虚拟手柄"
            : $"ViGEmBus 驱动正常　·　虚拟手柄 {pads.Pads.Count} 只，插着 {inPlace} 只";
        if (status.Text != text) status.Text = text;
    }

    void AppendLog()
    {
        string[] lines = pads.Log.Since(ref seenLog);
        if (lines.Length == 0) return;
        if (log.TextLength > 200000)
        {
            // keep the newer half, starting at a line
            string kept = log.Text[^100000..];
            log.Text = kept[(kept.IndexOf('\n') + 1)..];
        }
        log.AppendText(string.Join(Environment.NewLine, lines) + Environment.NewLine);
    }

    // The list's columns are sized here rather than by the automatic scaling, so that they are right at any scaling.
    void SizeColumns()
    {
        float scale = DeviceDpi / 96F;
        syncing = true;
        for (int i = 0; i < Columns.Length - 1; i++) list.Columns[i].Width = (int)(Columns[i].Width * scale);
        syncing = false;
        FillLastColumn();
    }

    bool filling;

    void FillLastColumn()
    {
        if (filling || list.Columns.Count != Columns.Length) return;
        filling = true;
        int used = 0;
        for (int i = 0; i < Columns.Length - 1; i++) used += list.Columns[i].Width;
        int least = (int)(Columns[^1].Width * DeviceDpi / 96F);
        int width = Math.Max(least, list.ClientSize.Width - used);
        if (list.Columns[^1].Width != width) list.Columns[^1].Width = width;
        filling = false;
    }

    Button BarButton(string text, int gap = 0)
    {
        var button = new QuietButton
        {
            Text = text, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, Anchor = AnchorStyles.Left,
            Padding = new Padding(8, 2, 8, 2), Margin = new Padding(gap, 0, 6, 0),
        };
        barButtons.Add(button);
        return button;
    }

    static void OpenPage(string address)
    {
        try
        {
            using Process? browser = Process.Start(new ProcessStartInfo(address) { UseShellExecute = true });
        }
        catch (Exception)
        {
            // no browser to open it with
        }
    }
}

/// <summary>The list of pads: a details view that repaints without flicker while the numbers change.</summary>
internal sealed class PadList : ListView
{
    public PadList()
    {
        View = View.Details;
        FullRowSelect = true;
        HideSelection = false;
        MultiSelect = true;
        HeaderStyle = ColumnHeaderStyle.Nonclickable;
        DoubleBuffered = true;
    }

    /// <summary>Rows are chosen without the list taking the focus (the window's "stay back" mode).</summary>
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool StayBack { get; set; }

    protected override void WndProc(ref Message m)
    {
        const int LeftDown = 0x0201, LeftDouble = 0x0203, RightDown = 0x0204, MiddleDown = 0x0207, ControlKey = 0x0008;
        if (StayBack && m.Msg is LeftDown or LeftDouble)
        {
            // The list takes the focus when it is clicked, which would activate the window. Choose the row
            // here instead: a plain click selects it alone, a click with Ctrl adds it or takes it out.
            long where = m.LParam.ToInt64();
            ListViewItem? hit = HitTest((short)(where & 0xFFFF), (short)((where >> 16) & 0xFFFF)).Item;
            bool toggle = (m.WParam.ToInt64() & ControlKey) != 0;
            if (!toggle)
            {
                foreach (ListViewItem other in SelectedItems.Cast<ListViewItem>().ToArray())
                {
                    if (other != hit) other.Selected = false;
                }
            }
            if (hit != null) hit.Selected = !toggle || !hit.Selected;
            return;
        }
        if (StayBack && m.Msg is RightDown or MiddleDown) return;
        base.WndProc(ref m);
    }
}

/// <summary>A button that can be told not to take the keyboard focus when it is clicked.</summary>
internal sealed class QuietButton : Button
{
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool TakesFocus
    {
        set => SetStyle(ControlStyles.Selectable, value);
    }
}

/// <summary>A check box that can be told not to take the keyboard focus when it is clicked.</summary>
internal sealed class QuietCheckBox : CheckBox
{
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool TakesFocus
    {
        set => SetStyle(ControlStyles.Selectable, value);
    }
}
