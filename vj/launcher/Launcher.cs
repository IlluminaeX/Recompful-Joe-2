// Recompful Joe 2 Launcher: pick your disc, compile the game on this PC, play.
// One borderless, resizable window with the comic look; everything is drawn by hand and scales with the window.
// Talks to "Recompful Joe 2.exe" (next to it): --check, --prepare --game=DISC, then runs it to play.
// Build: csc /target:winexe (vj\launcher\build.ps1). C# 5 only (the .NET Framework's compiler).
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Drawing.Text;
using System.Globalization;
using System.IO;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace RecompfulJoe2
{
    enum Kind { Chip, Toggle, Button, Big }

    class Widget
    {
        public string Id, Text, Group, Value;
        public RectangleF R;
        public Kind Kind;
    }

    class MainForm : Form
    {
        const int LW = 900, LH = 480;                 // the logical canvas between the film strips
        static readonly string Version = BuildInfo.Version;
        // palette: Joe's suit red, a cool cyan for headings, dark ink panels (kept low-contrast so it is easy on the eyes)
        static readonly Color Red = Color.FromArgb(226, 30, 58), RedHi = Color.FromArgb(250, 76, 100);
        static readonly Color Cyan = Color.FromArgb(104, 200, 240), Blue = Color.FromArgb(34, 104, 168), BlueHi = Color.FromArgb(50, 130, 200);
        static readonly Color Slate = Color.FromArgb(34, 36, 50), SlateHi = Color.FromArgb(54, 58, 80), Edge = Color.FromArgb(92, 98, 126), Soft = Color.FromArgb(228, 231, 242);

        // paths and settings
        string inst, dataDir, exe;
        Dictionary<string, string> cfg = new Dictionary<string, string>();
        string disc = "";

        // state
        enum St { Checking, NeedsSetup, Ready, Busy }
        St state = St.Checking;
        string status = "";
        bool statusBad;
        float progress;
        Process prep;
        bool closing;

        List<Widget> widgets = new List<Widget>();
        Widget hover, down;
        int capHover = -1, capDown = -1;              // 0 minimise, 1 maximise, 2 close
        float ds = 1f;                                // DPI scale
        float bar, sc, ox, oy;                        // film strip height, canvas scale and origin (pixels)
        Stopwatch clock = Stopwatch.StartNew();
        System.Windows.Forms.Timer anim = new System.Windows.Forms.Timer();
        Bitmap titleBmp; float titleScale;
        TextureBrush dots;
        Dictionary<string, Font> fonts = new Dictionary<string, Font>();
        bool snapshot;

        public MainForm(string dataArg, bool snap)
        {
            snapshot = snap;
            inst = AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\');
            exe = Path.Combine(inst, "Recompful Joe 2.exe");
            dataDir = dataArg ?? Environment.GetEnvironmentVariable("RECOMPLAUNCHER_DATA");
            if (string.IsNullOrEmpty(dataDir))
                dataDir = Path.Combine(inst, "data");
            Directory.CreateDirectory(dataDir);
            LoadSettings();

            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            FormBorderStyle = FormBorderStyle.None;
            StartPosition = FormStartPosition.CenterScreen;
            BackColor = Color.Black;
            Text = "Recompful Joe 2 Launcher";
            try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch (Exception) { }
            using (Graphics g = CreateGraphics()) ds = g.DpiX / 96f;
            ClientSize = new Size((int)(LW * ds), (int)((LH + 60) * ds));
            MinimumSize = new Size((int)(720 * ds), (int)(480 * ds));
            anim.Interval = 33;
            anim.Tick += delegate { if (WindowState != FormWindowState.Minimized) Invalidate(); };
            if (!snap) anim.Start();
            BuildWidgets();
            DoLayout();
        }

        // ---------- the launcher's own language (follows the Language row; English is the key) ----------
        static readonly Dictionary<string, string[]> Tr = new Dictionary<string, string[]> {
            { "GAME DISC", new[] { "DISQUE DE JEU", "SPIELDISC", "DISCO DEL JUEGO", "DISCO DI GIOCO" } },
            { "RESOLUTION", new[] { "RÉSOLUTION", "AUFLÖSUNG", "RESOLUCIÓN", "RISOLUZIONE" } },
            { "INPUT", new[] { "COMMANDES", "EINGABE", "CONTROL", "CONTROLLI" } },
            { "FACE BUTTONS", new[] { "BOUTONS", "TASTEN", "BOTONES", "PULSANTI" } },
            { "BUTTON ICONS", new[] { "ICÔNES", "SYMBOLE", "ICONOS", "ICONE" } },
            { "LANGUAGE (EU DISC)", new[] { "LANGUE (DISQUE EU)", "SPRACHE (EU-DISC)", "IDIOMA (DISCO EU)", "LINGUA (DISCO EU)" } },
            { "OPTIONS", new[] { "OPTIONS", "OPTIONEN", "OPCIONES", "OPZIONI" } },
            { "OPEN FOLDERS", new[] { "OUVRIR", "ORDNER ÖFFNEN", "ABRIR CARPETAS", "APRI CARTELLE" } },
            { "GAMEPAD", new[] { "MANETTE", "GAMEPAD", "MANDO", "GAMEPAD" } },
            { "KEYBOARD", new[] { "CLAVIER", "TASTATUR", "TECLADO", "TASTIERA" } },
            { "LABEL: CROSS = JUMP", new[] { "NOM : CROIX = SAUT", "NAME: X = SPRUNG", "NOMBRE: X = SALTO", "NOME: X = SALTO" } },
            { "POSITION", new[] { "POSITION", "POSITION", "POSICIÓN", "POSIZIONE" } },
            { "FULLSCREEN", new[] { "PLEIN ÉCRAN", "VOLLBILD", "PANTALLA COMPLETA", "SCHERMO INTERO" } },
            { "WIDESCREEN", new[] { "16:9", "BREITBILD", "PANORÁMICO", "PANORAMICO" } },
            { "SAVES", new[] { "PARTIES", "SPEICHER", "PARTIDAS", "SALVATAGGI" } },
            { "GAME FILES", new[] { "FICHIERS", "SPIELDATEN", "ARCHIVOS", "FILE" } },
            { "LOG", new[] { "JOURNAL", "LOG", "LOG", "LOG" } },
            { "COMPILE GAME", new[] { "COMPILER LE JEU", "SPIEL KOMPILIEREN", "COMPILAR JUEGO", "COMPILA GIOCO" } },
            { "RECOMPILE", new[] { "RECOMPILER", "NEU KOMPILIEREN", "RECOMPILAR", "RICOMPILA" } },
            { "COMPILING...", new[] { "COMPILATION...", "KOMPILIERE...", "COMPILANDO...", "COMPILAZIONE..." } },
            { "PLAY", new[] { "JOUER", "SPIELEN", "JUGAR", "GIOCA" } },
            { "DISC READY (CLICK TO CHANGE)", new[] { "DISQUE PRÊT (CLIQUER POUR CHANGER)", "DISC BEREIT (KLICKEN ZUM ÄNDERN)", "DISCO LISTO (CLIC PARA CAMBIAR)", "DISCO PRONTO (CLICCA PER CAMBIARE)" } },
            { "CLICK TO CHOOSE YOUR DISC (.ISO / .RVZ)", new[] { "CHOISIR LE DISQUE (.ISO / .RVZ)", "DISC AUSWÄHLEN (.ISO / .RVZ)", "ELEGIR DISCO (.ISO / .RVZ)", "SCEGLI IL DISCO (.ISO / .RVZ)" } },
            { "Game compiled. Press PLAY.", new[] { "Jeu compilé. Appuyez sur JOUER.", "Spiel kompiliert. Drücke SPIELEN.", "Juego compilado. Pulsa JUGAR.", "Gioco compilato. Premi GIOCA." } },
            { "Step 1: choose your disc. Step 2: COMPILE GAME.", new[] { "1. Choisissez le disque. 2. COMPILER LE JEU.", "1. Disc wählen. 2. SPIEL KOMPILIEREN.", "1. Elige el disco. 2. COMPILAR JUEGO.", "1. Scegli il disco. 2. COMPILA GIOCO." } },
            { "Compiling the game for your PC (about a minute)", new[] { "Compilation du jeu pour votre PC (environ 1 min)", "Spiel wird für deinen PC kompiliert (ca. 1 Min.)", "Compilando el juego para tu PC (aprox. 1 min)", "Compilazione del gioco per il tuo PC (circa 1 min)" } },
            { "Updated. Press COMPILE GAME once.", new[] { "Mis à jour. Compilez une fois.", "Aktualisiert. Einmal kompilieren.", "Actualizado. Compila una vez.", "Aggiornato. Compila una volta." } },
            { "Disc changed. Press RECOMPILE to rebuild from it.", new[] { "Disque changé. Appuyez sur RECOMPILER.", "Disc geändert. Drücke NEU KOMPILIEREN.", "Disco cambiado. Pulsa RECOMPILAR.", "Disco cambiato. Premi RICOMPILA." } },
            { "Disc chosen. Press COMPILE GAME.", new[] { "Disque choisi. Appuyez sur COMPILER LE JEU.", "Disc gewählt. Drücke SPIEL KOMPILIEREN.", "Disco elegido. Pulsa COMPILAR JUEGO.", "Disco scelto. Premi COMPILA GIOCO." } },
            { "Starting...", new[] { "Démarrage...", "Starte...", "Iniciando...", "Avvio..." } },
            { "Setup failed.", new[] { "Échec de la préparation.", "Einrichtung fehlgeschlagen.", "La preparación falló.", "Preparazione non riuscita." } },
            { "The game closed with an error.", new[] { "Le jeu s'est fermé sur une erreur.", "Das Spiel wurde mit einem Fehler beendet.", "El juego se cerró con un error.", "Il gioco si è chiuso con un errore." } },
            { "Recompful Joe 2.exe is missing next to the launcher.", new[] { "Recompful Joe 2.exe est absent à côté du lanceur.", "Recompful Joe 2.exe fehlt neben dem Launcher.", "Falta Recompful Joe 2.exe junto al lanzador.", "Recompful Joe 2.exe manca accanto al launcher." } },
            { "Choose your game disc first (the .iso, .rvz, ... file).", new[] { "Choisissez d'abord votre disque de jeu (fichier .iso, .rvz, ...).", "Wähle zuerst dein Spiel-Disc-Abbild (.iso, .rvz, ...).", "Elige primero el disco del juego (el archivo .iso, .rvz, ...).", "Scegli prima il disco di gioco (il file .iso, .rvz, ...)." } },
            { "Rebuild the game from your disc? This takes about a minute.", new[] { "Reconstruire le jeu depuis votre disque ? Cela prend environ une minute.", "Das Spiel von deiner Disc neu erstellen? Das dauert etwa eine Minute.", "¿Reconstruir el juego desde tu disco? Tarda aproximadamente un minuto.", "Ricostruire il gioco dal tuo disco? Richiede circa un minuto." } },
            { "Choose your Viewtiful Joe 2 (US or Europe) GameCube disc image", new[] { "Choisissez votre image disque GameCube de Viewtiful Joe 2 (US ou Europe)", "Wähle dein Viewtiful-Joe-GameCube-Disc-Abbild (US oder Europa)", "Elige tu imagen de disco de Viewtiful Joe 2 (EE. UU. o Europa) de GameCube", "Scegli l'immagine disco GameCube di Viewtiful Joe 2 (USA o Europa)" } },
        };
        string T(string en)
        {
            int i = cfg["language"] == "fr" ? 0 : cfg["language"] == "de" ? 1 : cfg["language"] == "es" ? 2 : cfg["language"] == "it" ? 3 : -1;
            string[] v;
            return i >= 0 && Tr.TryGetValue(en, out v) ? v[i] : en;
        }

        // ---------- settings ----------
        string IniPath { get { return Path.Combine(dataDir, "recompful.ini"); } }
        string DiscCfg { get { return Path.Combine(dataDir, "launcher.cfg"); } }

        void LoadSettings()
        {
            cfg["scale"] = "auto"; cfg["aspect"] = "16:9"; cfg["input"] = "auto"; cfg["face"] = "label"; cfg["button_icons"] = "auto";
            cfg["fullscreen"] = "1"; cfg["language"] = "en";
            try
            {
                if (File.Exists(IniPath))
                    foreach (string ln in File.ReadAllLines(IniPath))
                    {
                        int eq = ln.IndexOf('=');
                        if (eq < 1 || ln.TrimStart().StartsWith("#") || ln.TrimStart().StartsWith(";")) continue;
                        cfg[ln.Substring(0, eq).Trim()] = ln.Substring(eq + 1).Trim();
                    }
                if (File.Exists(DiscCfg))
                    foreach (string ln in File.ReadAllLines(DiscCfg))
                        if (ln.StartsWith("disc=")) disc = ln.Substring(5).Trim();
            }
            catch (Exception) { }
            if (cfg["face"] != "label" && cfg["face"] != "position") cfg["face"] = "label";
            if (Array.IndexOf(new[] { "en", "fr", "de", "es", "it" }, cfg["language"]) < 0) cfg["language"] = "en";
            if (Array.IndexOf(new[] { "auto", "xbox", "playstation", "switch", "original" }, cfg["button_icons"]) < 0) cfg["button_icons"] = "auto";
        }

        void SaveSettings()
        {
            try
            {
                Directory.CreateDirectory(dataDir);
                string[] known = { "scale", "aspect", "input", "face", "button_icons", "fullscreen", "language" };
                List<string> lines = new List<string>();
                HashSet<string> seen = new HashSet<string>();
                if (File.Exists(IniPath))
                    foreach (string ln in File.ReadAllLines(IniPath))
                    {
                        int eq = ln.IndexOf('=');
                        string k = eq > 0 ? ln.Substring(0, eq).Trim() : null;
                        if (k != null && Array.IndexOf(known, k) >= 0) { lines.Add(k + " = " + cfg[k]); seen.Add(k); }
                        else if (k == "audio" || k == "card") { }   // always on: dropped from old files
                        else lines.Add(ln);
                    }
                foreach (string k in known) if (!seen.Contains(k)) lines.Add(k + " = " + cfg[k]);
                File.WriteAllLines(IniPath, lines.ToArray(), new UTF8Encoding(false));
                File.WriteAllText(DiscCfg, "disc=" + disc + "\r\n", new UTF8Encoding(false));
            }
            catch (Exception) { }
        }

        // ---------- widgets ----------
        void Add(string id, string text, string group, string value, Kind kind, float x, float y, float w, float h)
        {
            widgets.Add(new Widget { Id = id, Text = text, Group = group, Value = value, Kind = kind, R = new RectangleF(x, y, w, h) });
        }

        void Row(string id, string group, Kind kind, string[][] items, float y)
        {
            float x0 = 488, total = 366, gap = 8, w = (total - gap * (items.Length - 1)) / items.Length, x = x0;
            foreach (string[] it in items) { Add(id, it[0], group, it[1], kind, x, y, w, 28); x += w + gap; }
        }

        void BuildWidgets()
        {
            Add("disc", "", null, null, Kind.Button, 488, 36, 366, 30);
            Row("chip", "scale", Kind.Chip, new[] { new[] { "AUTO", "auto" }, new[] { "1X", "1" }, new[] { "2X", "2" }, new[] { "3X", "3" }, new[] { "4X", "4" } }, 92);
            Row("chip", "input", Kind.Chip, new[] { new[] { "AUTO", "auto" }, new[] { "GAMEPAD", "pad" }, new[] { "KEYBOARD", "keyboard" } }, 144);
            Row("chip", "face", Kind.Chip, new[] { new[] { "LABEL: CROSS = JUMP", "label" }, new[] { "POSITION", "position" } }, 196);
            Row("chip", "button_icons", Kind.Chip, new[] { new[] { "AUTO", "auto" }, new[] { "XBOX", "xbox" }, new[] { "PS", "playstation" }, new[] { "SWITCH", "switch" }, new[] { "GC", "original" } }, 248);
            Row("chip", "language", Kind.Chip, new[] { new[] { "EN", "en" }, new[] { "FR", "fr" }, new[] { "DE", "de" }, new[] { "ES", "es" }, new[] { "IT", "it" } }, 300);
            Row("toggle", "toggle", Kind.Toggle, new[] { new[] { "FULLSCREEN", "fullscreen" }, new[] { "WIDESCREEN", "widescreen" } }, 352);
            Row("folder", "folder", Kind.Button, new[] { new[] { "SAVES", "saves" }, new[] { "GAME FILES", "game" }, new[] { "LOG", "log" } }, 404);
            Add("compile", "COMPILE GAME", null, null, Kind.Big, 44, 338, 396, 50);
            Add("play", "PLAY", null, null, Kind.Big, 44, 398, 396, 64);
        }

        bool IsOn(Widget w)
        {
            if (w.Kind == Kind.Toggle) return w.Value == "widescreen" ? cfg["aspect"] != "4:3" : cfg[w.Value] == "1";
            if (w.Kind == Kind.Chip) return cfg[w.Group] == w.Value;
            return false;
        }

        bool DiscUsable() { return disc.Length > 0 && File.Exists(disc); }
        bool Extracted() { return File.Exists(Path.Combine(dataDir, "orig", "sys", "boot.bin")); }

        bool IsEnabled(Widget w)
        {
            if (w.Id == "play") return state == St.Ready;
            if (w.Id == "compile") return state != St.Busy && state != St.Checking && (DiscUsable() || Extracted());
            if (state == St.Busy) return w.Id == "folder";
            return true;
        }

        void Activate(Widget w)
        {
            if (!IsEnabled(w)) return;
            switch (w.Id)
            {
                case "chip": cfg[w.Group] = w.Value; SaveSettings(); break;
                case "toggle":
                    if (w.Value == "widescreen") cfg["aspect"] = cfg["aspect"] == "4:3" ? "16:9" : "4:3";
                    else cfg[w.Value] = cfg[w.Value] == "1" ? "0" : "1";
                    SaveSettings(); break;
                case "folder": OpenFolder(w.Value); break;
                case "disc": ChooseDisc(); break;
                case "compile": Compile(); break;
                case "play": Play(); break;
            }
            Invalidate();
        }

        void OpenFolder(string what)
        {
            try
            {
                string p = what == "saves" ? Path.Combine(dataDir, "saves") : what == "game" ? Path.Combine(dataDir, "orig") : dataDir;
                if (what == "log")
                {
                    string log = Path.Combine(dataDir, "run.log");
                    if (File.Exists(log)) { Process.Start("notepad.exe", "\"" + log + "\""); return; }
                }
                Directory.CreateDirectory(p);
                Process.Start("explorer.exe", "\"" + p + "\"");
            }
            catch (Exception) { }
        }


        void ChooseDisc()
        {
            using (OpenFileDialog d = new OpenFileDialog())
            {
                d.Title = T("Choose your Viewtiful Joe 2 (US or Europe) GameCube disc image");
                d.Filter = "GameCube disc images|*.iso;*.rvz;*.gcm;*.wia;*.ciso;*.gcz|All files|*.*";
                if (disc.Length > 0 && File.Exists(disc)) d.InitialDirectory = Path.GetDirectoryName(disc);
                if (d.ShowDialog(this) == DialogResult.OK)
                {
                    disc = d.FileName; SaveSettings();
                    SetStatus(state == St.Ready ? "Disc changed. Press RECOMPILE to rebuild from it." : "Disc chosen. Press COMPILE GAME.", false);
                }
            }
        }

        void SetStatus(string s, bool bad) { status = s; statusBad = bad; Invalidate(); }

        // ---------- child process ----------
        Process Start(string args, DataReceivedEventHandler onOut, DataReceivedEventHandler onErr)
        {
            ProcessStartInfo psi = new ProcessStartInfo(exe, args);
            psi.UseShellExecute = false; psi.CreateNoWindow = true; psi.WorkingDirectory = inst;
            psi.RedirectStandardOutput = true; psi.RedirectStandardError = true;
            psi.StandardOutputEncoding = Encoding.UTF8; psi.StandardErrorEncoding = Encoding.UTF8;
            Process p = new Process(); p.StartInfo = psi; p.EnableRaisingEvents = true;
            if (onOut != null) p.OutputDataReceived += onOut;
            if (onErr != null) p.ErrorDataReceived += onErr;
            p.Start(); p.BeginOutputReadLine(); p.BeginErrorReadLine();
            return p;
        }

        static string Q(string s) { return "\"" + s + "\""; }

        public void CheckReady()
        {
            if (!File.Exists(exe)) { state = St.NeedsSetup; SetStatus("Recompful Joe 2.exe is missing next to the launcher.", true); return; }
            ThreadPool.QueueUserWorkItem(delegate
            {
                int rc = 1;
                try
                {
                    Process p = Start("--check --data " + Q(dataDir), null, null);
                    p.WaitForExit(20000); rc = p.HasExited ? p.ExitCode : 1;
                }
                catch (Exception) { }
                try
                {
                    BeginInvoke(new Action(delegate
                    {
                        if (state == St.Busy) return;
                        state = rc == 0 ? St.Ready : St.NeedsSetup;
                        bool updated = state != St.Ready && Extracted() && File.Exists(Path.Combine(dataDir, "recompful.dll"));   // built by an older version
                        SetStatus(state == St.Ready ? "Game compiled. Press PLAY." : updated ? "Updated. Press COMPILE GAME once." : "Step 1: choose your disc. Step 2: COMPILE GAME.", false);
                    }));
                }
                catch (Exception) { }
            });
        }

        void Compile()
        {
            if (state == St.Busy) return;
            bool redo = state == St.Ready;
            if (!DiscUsable() && !Extracted()) { MessageBox.Show(this, T("Choose your game disc first (the .iso, .rvz, ... file)."), "Recompful Joe 2"); return; }
            if (redo && MessageBox.Show(this, T("Rebuild the game from your disc? This takes about a minute."), "Recompful Joe 2", MessageBoxButtons.OKCancel) != DialogResult.OK) return;
            SaveSettings();
            state = St.Busy; progress = 0; SetStatus("Starting...", false);
            string why = null, err = "";
            string args = "--prepare --data " + Q(dataDir) + " --game=" + Q(disc.Length > 0 ? disc : "none") + (redo ? " --force" : "");
            try
            {
                prep = Start(args,
                    delegate (object s, DataReceivedEventArgs e)
                    {
                        if (e.Data == null || closing) return;
                        string ln = e.Data;
                        BeginInvoke(new Action(delegate
                        {
                            if (ln.StartsWith("progress "))
                            {
                                string[] parts = ln.Split(new[] { ' ' }, 3);
                                float f;
                                if (parts.Length >= 2 && float.TryParse(parts[1], NumberStyles.Float, CultureInfo.InvariantCulture, out f)) progress = Math.Max(0, Math.Min(1, f));
                                if (parts.Length == 3) SetStatus(parts[2], false);
                            }
                            else if (ln.StartsWith("wrong-input ")) { string[] parts = ln.Split(new[] { ' ' }, 3); why = parts.Length == 3 ? parts[2] : "that is not the right disc"; }
                        }));
                    },
                    delegate (object s, DataReceivedEventArgs e) { if (e.Data != null) err += e.Data + "\n"; });
                Process me = prep;
                me.Exited += delegate
                {
                    int rc = -1;
                    try { me.WaitForExit(); rc = me.ExitCode; } catch (Exception) { }
                    if (closing) return;
                    BeginInvoke(new Action(delegate
                    {
                        prep = null;
                        if (rc == 0) { state = St.Ready; progress = 1; SetStatus("Game compiled. Press PLAY.", false); }
                        else
                        {
                            state = St.NeedsSetup; progress = 0;
                            string m = why ?? (err.Trim().Length > 0 ? err.Trim() : "Setup failed. See setup.log in the data folder.");
                            SetStatus(why != null ? "Wrong disc: " + why : "Setup failed.", true);
                            MessageBox.Show(this, m, "Recompful Joe 2", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                        }
                    }));
                };
            }
            catch (Exception ex) { state = St.NeedsSetup; SetStatus("Could not start the setup: " + ex.Message, true); }
        }

        void Play()
        {
            if (state != St.Ready) return;
            SaveSettings();
            SetStatus("Starting...", false);
            try
            {
                Process p = Start("--data " + Q(dataDir), null, null);
                DateTime t0 = DateTime.UtcNow;
                System.Windows.Forms.Timer t = new System.Windows.Forms.Timer(); t.Interval = 150;
                t.Tick += delegate
                {
                    bool up = false;
                    try { p.Refresh(); up = p.MainWindowHandle != IntPtr.Zero; } catch (Exception) { }
                    if (p.HasExited && p.ExitCode != 0)
                    {
                        t.Stop();
                        string tail = "";
                        try { string[] l = File.ReadAllLines(Path.Combine(dataDir, "run.log")); tail = string.Join("\n", l, Math.Max(0, l.Length - 8), Math.Min(8, l.Length)); } catch (Exception) { }
                        SetStatus("The game closed with an error.", true);
                        MessageBox.Show(this, "The game exited with code 0x" + p.ExitCode.ToString("X") + ".\n\n" + tail + "\n\nLog: " + Path.Combine(dataDir, "run.log"), "Recompful Joe 2", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                    }
                    else if (up || p.HasExited || (DateTime.UtcNow - t0).TotalSeconds > 8) { t.Stop(); Close(); }
                };
                t.Start();
            }
            catch (Exception ex) { SetStatus("Could not start the game: " + ex.Message, true); }
        }

        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            closing = true;
            if (prep != null)
            {
                try
                {
                    ProcessStartInfo k = new ProcessStartInfo("taskkill.exe", "/T /F /PID " + prep.Id);
                    k.CreateNoWindow = true; k.UseShellExecute = false;
                    Process.Start(k).WaitForExit(3000);
                }
                catch (Exception) { }
            }
            base.OnFormClosing(e);
        }

        // ---------- window behaviour ----------
        protected override CreateParams CreateParams
        {
            get { CreateParams cp = base.CreateParams; cp.Style |= 0x00040000 | 0x00020000 | 0x00010000; return cp; }
        }

        const int HTCLIENT = 1, HTCAPTION = 2, HTLEFT = 10, HTRIGHT = 11, HTTOP = 12, HTTOPLEFT = 13, HTTOPRIGHT = 14, HTBOTTOM = 15, HTBOTTOMLEFT = 16, HTBOTTOMRIGHT = 17;

        protected override void WndProc(ref Message m)
        {
            if (m.Msg == 0x83 && m.WParam != IntPtr.Zero) { m.Result = IntPtr.Zero; return; }          // WM_NCCALCSIZE: no frame
            if (m.Msg == 0x84)                                                                         // WM_NCHITTEST
            {
                long lp = m.LParam.ToInt64();
                Point p = PointToClient(new Point((short)(lp & 0xFFFF), (short)((lp >> 16) & 0xFFFF)));
                int e = (int)(6 * ds), w = ClientSize.Width, h = ClientSize.Height;
                if (WindowState == FormWindowState.Normal)
                {
                    bool l = p.X < e, r = p.X >= w - e, t = p.Y < e, b = p.Y >= h - e;
                    if (t && l) { m.Result = (IntPtr)HTTOPLEFT; return; }
                    if (t && r) { m.Result = (IntPtr)HTTOPRIGHT; return; }
                    if (b && l) { m.Result = (IntPtr)HTBOTTOMLEFT; return; }
                    if (b && r) { m.Result = (IntPtr)HTBOTTOMRIGHT; return; }
                    if (l) { m.Result = (IntPtr)HTLEFT; return; }
                    if (r) { m.Result = (IntPtr)HTRIGHT; return; }
                    if (t) { m.Result = (IntPtr)HTTOP; return; }
                    if (b) { m.Result = (IntPtr)HTBOTTOM; return; }
                }
                if (p.Y < bar && CaptionButtonAt(p) < 0) { m.Result = (IntPtr)HTCAPTION; return; }
                m.Result = (IntPtr)HTCLIENT; return;
            }
            if (m.Msg == 0xA3) { ToggleMaximize(); return; }                                           // double click on the caption
            if (m.Msg == 0x24)                                                                         // WM_GETMINMAXINFO: stay off the taskbar
            {
                try
                {
                    Screen s = Screen.FromHandle(Handle);
                    Rectangle wa = s.WorkingArea, sb = s.Bounds;
                    MaximizedBounds = new Rectangle(wa.X - sb.X, wa.Y - sb.Y, wa.Width, wa.Height);
                }
                catch (Exception) { }
            }
            base.WndProc(ref m);
        }

        void ToggleMaximize() { WindowState = WindowState == FormWindowState.Maximized ? FormWindowState.Normal : FormWindowState.Maximized; }

        int CaptionButtonAt(Point p)
        {
            float bw = (int)Math.Round(46 * ds);
            if (p.Y < 0 || p.Y >= bar) return -1;
            float fromRight = ClientSize.Width - p.X;
            if (fromRight < 0 || fromRight > bw * 3) return -1;
            return 2 - (int)(fromRight / bw);
        }

        // ---------- layout and input ----------
        void DoLayout()
        {
            bar = 30 * ds;
            float w = ClientSize.Width, h = ClientSize.Height;
            sc = Math.Min(w / LW, (h - 2 * bar) / LH);
            if (sc < 0.2f) sc = 0.2f;
            ox = (w - LW * sc) / 2; oy = bar + ((h - 2 * bar) - LH * sc) / 2;
        }

        protected override void OnResize(EventArgs e) { DoLayout(); base.OnResize(e); Invalidate(); }

        PointF ToLogical(Point p) { return new PointF((p.X - ox) / sc, (p.Y - oy) / sc); }

        Widget HitWidget(Point p)
        {
            PointF q = ToLogical(p);
            for (int i = widgets.Count - 1; i >= 0; i--) if (widgets[i].R.Contains(q)) return widgets[i];
            return null;
        }

        protected override void OnMouseMove(MouseEventArgs e)
        {
            capHover = CaptionButtonAt(e.Location);
            Widget w = capHover >= 0 ? null : HitWidget(e.Location);
            hover = w;
            Cursor = (w != null && IsEnabled(w)) || capHover >= 0 ? Cursors.Hand : Cursors.Default;
            base.OnMouseMove(e);
        }
        protected override void OnMouseLeave(EventArgs e) { hover = null; capHover = -1; base.OnMouseLeave(e); }
        protected override void OnMouseDown(MouseEventArgs e)
        {
            if (e.Button == MouseButtons.Left) { capDown = CaptionButtonAt(e.Location); down = capDown >= 0 ? null : HitWidget(e.Location); }
            base.OnMouseDown(e);
        }
        protected override void OnMouseUp(MouseEventArgs e)
        {
            if (e.Button == MouseButtons.Left)
            {
                int c = CaptionButtonAt(e.Location);
                if (c >= 0 && c == capDown)
                {
                    if (c == 0) WindowState = FormWindowState.Minimized;
                    else if (c == 1) ToggleMaximize();
                    else Close();
                }
                else if (c < 0)
                {
                    Widget w = HitWidget(e.Location);
                    if (w != null && w == down) Activate(w);
                }
            }
            down = null; capDown = -1;
            base.OnMouseUp(e);
        }
        protected override bool ProcessCmdKey(ref Message msg, Keys k)
        {
            if (k == Keys.Enter)
            {
                string id = state == St.Ready ? "play" : "compile";
                Widget w = widgets.Find(delegate (Widget x) { return x.Id == id; });
                if (w != null) Activate(w);
                return true;
            }
            return base.ProcessCmdKey(ref msg, k);
        }

        // ---------- drawing ----------
        Font F(string name, float px, FontStyle st)
        {
            string key = name + px.ToString(CultureInfo.InvariantCulture) + (int)st;
            Font f;
            if (!fonts.TryGetValue(key, out f)) { f = new Font(name, px, st, GraphicsUnit.Pixel); fonts[key] = f; }
            return f;
        }

        static PointF[] Para(RectangleF r, float k)
        {
            return new[] { new PointF(r.X + k, r.Y), new PointF(r.Right, r.Y), new PointF(r.Right - k, r.Bottom), new PointF(r.X, r.Bottom) };
        }

        static StringFormat Center()
        {
            StringFormat sf = new StringFormat(StringFormat.GenericTypographic);
            sf.Alignment = StringAlignment.Center; sf.LineAlignment = StringAlignment.Center; sf.Trimming = StringTrimming.EllipsisCharacter;
            sf.FormatFlags |= StringFormatFlags.NoWrap;
            return sf;
        }

        protected override void OnPaint(PaintEventArgs e) { Render(e.Graphics, ClientSize.Width, ClientSize.Height); }

        public Bitmap Snapshot(int w, int h)
        {
            ClientSize = new Size(w, h); DoLayout();
            Bitmap bm = new Bitmap(w, h);
            using (Graphics g = Graphics.FromImage(bm)) Render(g, w, h);
            return bm;
        }

        public void ForceState(string s)
        {
            if (s == "ready") { state = St.Ready; SetStatus("Game compiled. Press PLAY.", false); }
            else if (s == "busy") { state = St.Busy; progress = 0.42f; SetStatus("Compiling the game for your PC (about a minute)", false); }
            else { state = St.NeedsSetup; SetStatus("Step 1: choose your disc. Step 2: COMPILE GAME.", false); }
        }

        void Render(Graphics g, int W, int H)
        {
            float t = snapshot ? 1.5f : (float)clock.Elapsed.TotalSeconds;
            g.SmoothingMode = SmoothingMode.AntiAlias; g.TextRenderingHint = TextRenderingHint.AntiAliasGridFit;
            DrawBackground(g, W, H, t);
            GraphicsState gs = g.Save();
            g.TranslateTransform(ox, oy); g.ScaleTransform(sc, sc);
            DrawContent(g, t);
            g.Restore(gs);
            DrawStrips(g, W, H, t);
        }

        void DrawBackground(Graphics g, int W, int H, float t)
        {
            g.Clear(Color.FromArgb(14, 10, 22));
            float cx = ox + 250 * sc, cy = oy + 230 * sc, R = (float)Math.Sqrt((double)W * W + (double)H * H);
            int n = 36;
            float rot = t * 0.07f;
            g.SmoothingMode = SmoothingMode.HighSpeed;
            using (Brush a = new SolidBrush(Color.FromArgb(46, 10, 32)))
            using (Brush b = new SolidBrush(Color.FromArgb(27, 8, 25)))
                for (int i = 0; i < n; i++)
                {
                    double a0 = rot + i * 2 * Math.PI / n, a1 = rot + (i + 0.5) * 2 * Math.PI / n;
                    PointF[] tri = { new PointF(cx, cy), new PointF((float)(cx + R * Math.Cos(a0)), (float)(cy + R * Math.Sin(a0))), new PointF((float)(cx + R * Math.Cos(a1)), (float)(cy + R * Math.Sin(a1))) };
                    g.FillPolygon(i % 2 == 0 ? a : b, tri);
                }
            g.SmoothingMode = SmoothingMode.AntiAlias;
            // pulsing glow behind the title
            float pulse = 0.85f + 0.15f * (float)Math.Sin(t * 1.6);
            using (GraphicsPath gp = new GraphicsPath())
            {
                gp.AddEllipse(cx - 330 * sc * pulse, cy - 230 * sc * pulse, 660 * sc * pulse, 460 * sc * pulse);
                using (PathGradientBrush pg = new PathGradientBrush(gp))
                {
                    pg.CenterColor = Color.FromArgb(105, 226, 40, 84); pg.SurroundColors = new[] { Color.FromArgb(0, 226, 40, 84) };
                    g.FillPath(pg, gp);
                }
            }
            // halftone dots drifting towards the corner
            if (dots == null)
            {
                Bitmap tile = new Bitmap(24, 24);
                using (Graphics tg = Graphics.FromImage(tile))
                {
                    tg.SmoothingMode = SmoothingMode.AntiAlias;
                    using (Brush d = new SolidBrush(Color.FromArgb(64, 200, 40, 90)))
                    { tg.FillEllipse(d, 3, 3, 6, 6); tg.FillEllipse(d, 15, 15, 6, 6); }
                }
                dots = new TextureBrush(tile, WrapMode.Tile);
            }
            GraphicsState gs = g.Save();
            using (GraphicsPath clip = new GraphicsPath())
            {
                float rr = 0.62f * H;
                clip.AddEllipse(W - rr * 1.5f, H - rr, rr * 3f, rr * 2f);
                g.SetClip(clip);
                dots.ResetTransform();
                dots.TranslateTransform((t * 10f) % 24f, (t * 6f) % 24f);
                g.FillRectangle(dots, 0, 0, W, H);
            }
            g.Restore(gs);
        }

        void EnsureTitle()
        {
            if (titleBmp != null && Math.Abs(titleScale - sc) < 0.004f) return;
            titleScale = sc;
            int bw = (int)(450 * sc) + 2, bh = (int)(290 * sc) + 2;
            if (titleBmp != null) titleBmp.Dispose();
            titleBmp = new Bitmap(Math.Max(8, bw), Math.Max(8, bh));
            using (Graphics g = Graphics.FromImage(titleBmp))
            {
                g.SmoothingMode = SmoothingMode.AntiAlias; g.TextRenderingHint = TextRenderingHint.AntiAlias;
                g.ScaleTransform(sc, sc);
                GraphicsState s0 = g.Save();
                g.TranslateTransform(36, 56); g.RotateTransform(-5);
                DrawTitle(g, "RECOMPFUL", 330f, 92f, new PointF(0, 0), Color.FromArgb(190, 240, 255), Color.FromArgb(52, 146, 226));
                DrawTitle(g, "JOE", 0f, 128f, new PointF(44, 62), Color.White, Color.FromArgb(255, 96, 112));
                DrawTitle(g, "2", 0f, 150f, new PointF(188, 44), Color.FromArgb(255, 170, 190), Color.FromArgb(226, 30, 58));
                g.Restore(s0);
            }
        }

        static void DrawTitle(Graphics g, string s, float fitWidth, float size, PointF p, Color top, Color bot)
        {
            FontFamily ff = new FontFamily("Impact");
            if (fitWidth > 0)
            {
                using (GraphicsPath probe = new GraphicsPath())
                {
                    probe.AddString(s, ff, (int)FontStyle.Regular, 100f, new PointF(0, 0), StringFormat.GenericDefault);
                    RectangleF pb = probe.GetBounds();
                    size = Math.Min(size, 100f * fitWidth / Math.Max(1f, pb.Width));
                }
            }
            using (GraphicsPath gp = new GraphicsPath())
            {
                gp.AddString(s, ff, (int)FontStyle.Regular, size, p, StringFormat.GenericDefault);
                RectangleF r0 = gp.GetBounds();
                using (Matrix m = new Matrix())
                {
                    m.Shear(-0.18f, 0f);                                    // the comic slant (Impact has no italic)
                    m.Translate(r0.Bottom * 0.18f, 0f);
                    gp.Transform(m);
                }
                RectangleF r = gp.GetBounds();
                using (Matrix m = new Matrix())
                {
                    m.Translate(7, 7);
                    using (GraphicsPath sh = (GraphicsPath)gp.Clone())
                    {
                        sh.Transform(m);
                        using (Brush b = new SolidBrush(Red)) g.FillPath(b, sh);
                    }
                }
                using (Pen o = new Pen(Color.Black, 12)) { o.LineJoin = LineJoin.Round; g.DrawPath(o, gp); }
                using (Brush b = new LinearGradientBrush(new RectangleF(r.X, r.Y, r.Width, Math.Max(1, r.Height)), top, bot, 90f)) g.FillPath(b, gp);
                using (Pen o = new Pen(Color.FromArgb(120, 0, 0, 0), 1.5f)) g.DrawPath(o, gp);
            }
        }

        void DrawContent(Graphics g, float t)
        {
            EnsureTitle();
            g.DrawImage(titleBmp, new RectangleF(0, -6, titleBmp.Width / sc, titleBmp.Height / sc));
            // panel
            PointF[] pn = { new PointF(470, 12), new PointF(874, 6), new PointF(866, 470), new PointF(462, 476) };
            using (Brush b = new SolidBrush(Color.FromArgb(236, 14, 14, 26))) g.FillPolygon(b, pn);
            using (Pen p = new Pen(Cyan, 2.5f)) { p.LineJoin = LineJoin.Round; g.DrawPolygon(p, pn); }
            string[] heads = { "GAME DISC", "RESOLUTION", "INPUT", "FACE BUTTONS", "BUTTON ICONS", "LANGUAGE (EU DISC)", "OPTIONS", "OPEN FOLDERS" };
            float[] hy = { 16, 68, 120, 172, 224, 276, 328, 380 };
            using (Brush b = new SolidBrush(Cyan))
                for (int i = 0; i < heads.Length; i++) g.DrawString(T(heads[i]), F("Impact", 16, FontStyle.Regular), b, 488, hy[i]);
            foreach (Widget w in widgets) DrawWidget(g, w, t);
            // status + progress
            using (StringFormat sf = new StringFormat(StringFormat.GenericTypographic))
            {
                sf.Trimming = StringTrimming.EllipsisCharacter; sf.FormatFlags |= StringFormatFlags.NoWrap;
                Color c = statusBad ? Color.FromArgb(255, 140, 140) : Soft;
                g.DrawString(T(status), F("Segoe UI", 15, FontStyle.Bold), Brushes.Black, new RectangleF(45, 296, 396, 22), sf);
                using (Brush b = new SolidBrush(c)) g.DrawString(T(status), F("Segoe UI", 15, FontStyle.Bold), b, new RectangleF(44, 295, 396, 22), sf);
            }
            if (state == St.Busy)
            {
                RectangleF br = new RectangleF(44, 320, 396, 14);
                g.FillRectangle(Brushes.Black, br);
                float fw = (br.Width - 4) * progress;
                if (fw > 1)
                {
                    using (Brush b = new LinearGradientBrush(new RectangleF(br.X, br.Y, br.Width, br.Height), Cyan, Blue, 0f))
                        g.FillRectangle(b, br.X + 2, br.Y + 2, fw, br.Height - 4);
                }
                using (Pen p = new Pen(Edge, 2)) g.DrawRectangle(p, br.X, br.Y, br.Width, br.Height);
            }
        }

        void DrawWidget(Graphics g, Widget w, float t)
        {
            bool en = IsEnabled(w), hv = hover == w && en, pr = down == w && hv;
            RectangleF r = w.R;
            if (pr) r.Offset(0, 2);
            if (w.Kind == Kind.Big) { DrawBig(g, w, r, en, hv, t); return; }
            string text = T(w.Text);
            bool on = IsOn(w);
            if (w.Id == "disc")
            {
                on = true;
                if (disc.Length > 0) text = (File.Exists(disc) ? "" : "(missing) ") + Path.GetFileName(disc);
                else text = T(Extracted() ? "DISC READY (CLICK TO CHANGE)" : "CLICK TO CHOOSE YOUR DISC (.ISO / .RVZ)");
            }
            Color fill, border, txt;
            if (!en) { fill = Color.FromArgb(26, 27, 36); border = Color.FromArgb(62, 64, 80); txt = Color.FromArgb(110, 112, 128); }
            else if (w.Id == "disc") { fill = hv ? BlueHi : Blue; border = Cyan; txt = Color.White; }
            else if (on) { fill = hv ? RedHi : Red; border = Color.FromArgb(255, 150, 164); txt = Color.White; }
            else { fill = hv ? SlateHi : Slate; border = hv ? Cyan : Edge; txt = Soft; }
            PointF[] pts = Para(r, 8);
            using (Brush b = new SolidBrush(fill)) g.FillPolygon(b, pts);
            using (Pen p = new Pen(border, 2)) { p.LineJoin = LineJoin.Round; g.DrawPolygon(p, pts); }
            if (w.Kind == Kind.Toggle)
            {   // a check box inside the chip
                RectangleF cb = new RectangleF(r.X + 14, r.Y + r.Height / 2 - 6, 12, 12);
                using (Pen p = new Pen(txt, 2)) g.DrawRectangle(p, cb.X, cb.Y, cb.Width, cb.Height);
                if (on) using (Pen p = new Pen(txt, 3)) { g.DrawLine(p, cb.X + 2, cb.Y + 6, cb.X + 5, cb.Y + 9); g.DrawLine(p, cb.X + 5, cb.Y + 9, cb.X + 10, cb.Y + 2); }
            }
            float pad = w.Kind == Kind.Toggle ? 32 : 6;
            RectangleF tr = new RectangleF(r.X + pad, r.Y, r.Width - pad - 6, r.Height);
            using (StringFormat sf = Center())
            using (Brush tb = new SolidBrush(txt))
                g.DrawString(text, F("Segoe UI", w.Id == "disc" ? 14.5f : (w.Kind == Kind.Toggle ? 12.5f : (w.Id == "folder" ? 11.5f : 13.5f)), FontStyle.Bold), tb, tr, sf);
        }

        void DrawBig(Graphics g, Widget w, RectangleF r, bool en, bool hv, float t)
        {
            bool play = w.Id == "play";
            string text = T(w.Text);
            Color fill, border;
            if (play)
            {
                if (en) { float k = 0.5f + 0.5f * (float)Math.Sin(t * 4); fill = hv ? Color.FromArgb(255, 60, 80) : Red; border = Color.FromArgb(255, (int)(200 + 55 * k), (int)(150 + 60 * k), (int)(160 + 60 * k)); }
                else { fill = Color.FromArgb(38, 40, 54); border = Color.FromArgb(84, 88, 112); }
            }
            else if (state == St.Busy) { text = T("COMPILING..."); fill = Color.FromArgb(38, 40, 54); border = Color.FromArgb(84, 88, 112); }
            else if (state == St.Ready) { text = T("RECOMPILE"); fill = hv ? SlateHi : Slate; border = hv ? Cyan : Edge; }
            else if (en) { fill = hv ? BlueHi : Blue; border = Cyan; }
            else { fill = Color.FromArgb(38, 40, 54); border = Color.FromArgb(84, 88, 112); }
            PointF[] pts = Para(r, play ? 20 : 16);
            using (Brush b = new SolidBrush(fill)) g.FillPolygon(b, pts);
            using (Pen p = new Pen(border, 4)) { p.LineJoin = LineJoin.Round; g.DrawPolygon(p, pts); }
            float em = play ? 44f : 28f;
            bool dark = false;
            Color face = dark ? Color.Black : (en || (!play && state == St.Ready) ? Color.White : Color.FromArgb(120, 124, 144));
            using (StringFormat sf = Center())
            using (GraphicsPath gp = new GraphicsPath())
            {
                float shift = play && !en ? 30 : 0;
                RectangleF tr = new RectangleF(r.X + shift, r.Y, r.Width - shift, r.Height);
                gp.AddString(text, new FontFamily("Impact"), (int)FontStyle.Regular, em, tr, sf);
                if (!dark) using (Pen o = new Pen(Color.Black, play ? 6 : 4)) { o.LineJoin = LineJoin.Round; g.DrawPath(o, gp); }
                using (Brush b = new SolidBrush(face)) g.FillPath(b, gp);
            }
            if (play && !en)
            {   // padlock
                float lx = r.X + r.Width / 2 - 78, ly = r.Y + r.Height / 2;
                Color lc = Color.FromArgb(150, 150, 158);
                using (Pen p = new Pen(lc, 4)) g.DrawArc(p, lx - 8, ly - 20, 16, 20, 180, 180);
                using (Brush b = new SolidBrush(lc)) g.FillRectangle(b, lx - 13, ly - 8, 26, 20);
                using (Brush b = new SolidBrush(Color.FromArgb(46, 46, 52))) g.FillEllipse(b, lx - 3, ly - 1, 6, 6);
            }
        }

        void DrawStrips(Graphics g, int W, int H, float t)
        {
            g.SmoothingMode = SmoothingMode.HighSpeed;
            int barH = (int)Math.Round(bar), capW = (int)Math.Round(46 * ds);
            float pitch = 26 * ds, hole = 14 * ds, off = (t * 70 * ds) % pitch;     // the holes run to the left
            Color stripBg = Color.FromArgb(8, 8, 14);
            using (Brush sb = new SolidBrush(stripBg)) { g.FillRectangle(sb, 0, 0, W, barH); g.FillRectangle(sb, 0, H - barH, W, barH); }
            using (Brush wb = new SolidBrush(Color.FromArgb(196, 200, 214)))
                for (float x = -off; x < W; x += pitch)
                {
                    g.FillRectangle(wb, x, 8 * ds, hole, hole);
                    g.FillRectangle(wb, x, H - barH + 8 * ds, hole, hole);
                }
            using (Pen p = new Pen(Color.FromArgb(60, 64, 82), 1))
            {
                g.DrawLine(p, 0, barH - 1, W, barH - 1);
                g.DrawLine(p, 0, H - barH, W, H - barH);
            }
            g.SmoothingMode = SmoothingMode.AntiAlias;
            using (StringFormat sf = new StringFormat(StringFormat.GenericTypographic))
            {
                sf.LineAlignment = StringAlignment.Center;
                Font tf = F("Impact", 14 * ds, FontStyle.Regular);
                string title = "RECOMPFUL JOE 2 LAUNCHER";
                SizeF sz = g.MeasureString(title, tf, 600, sf);
                using (Brush bb = new SolidBrush(stripBg)) g.FillRectangle(bb, 0, 3 * ds, sz.Width + 14 * ds, barH - 6 * ds);
                using (Brush b = new SolidBrush(Cyan)) g.DrawString(title, tf, b, new RectangleF(6 * ds, 0, 600, barH), sf);
                Font vf = F("Segoe UI", 12 * ds, FontStyle.Bold);
                string ver = "v" + Version;
                SizeF vz = g.MeasureString(ver, vf, 200, sf);
                using (Brush bb = new SolidBrush(stripBg)) g.FillRectangle(bb, W - vz.Width - 20 * ds, H - barH + 3 * ds, vz.Width + 20 * ds, barH - 6 * ds);
                using (Brush b = new SolidBrush(Color.FromArgb(150, 156, 178))) g.DrawString(ver, vf, b, new RectangleF(W - vz.Width - 13 * ds, H - barH, 200, barH), sf);
            }
            using (Pen p = new Pen(Color.FromArgb(120, Cyan), 1)) g.DrawRectangle(p, 0, 0, W - 1, H - 1);
            // window buttons: one solid block flush with the top-right corner, no gaps
            for (int i = 0; i < 3; i++)
            {
                int x0 = W - capW * (3 - i) - (i == 0 ? 0 : 0), x1 = i == 2 ? W : W - capW * (2 - i);
                Rectangle cr = new Rectangle(x0, 0, x1 - x0, barH);
                Color bg = Color.FromArgb(20, 22, 34);
                if (capHover == i) bg = i == 2 ? Red : Color.FromArgb(58, 62, 84);
                using (Brush b = new SolidBrush(bg)) g.FillRectangle(b, cr);
                Color fg = capHover == i ? Color.White : Soft;
                using (Pen p = new Pen(fg, 1.6f * ds))
                {
                    float cx = cr.X + cr.Width / 2f, cy = barH / 2f, s = 5.5f * ds;
                    if (i == 0) g.DrawLine(p, cx - s, cy + s * 0.6f, cx + s, cy + s * 0.6f);
                    else if (i == 1)
                    {
                        if (WindowState == FormWindowState.Maximized)
                        {
                            g.DrawRectangle(p, cx - s, cy - s * 0.4f, s * 1.4f, s * 1.4f);
                            g.DrawLine(p, cx - s * 0.4f, cy - s * 0.4f, cx - s * 0.4f, cy - s); g.DrawLine(p, cx - s * 0.4f, cy - s, cx + s, cy - s);
                            g.DrawLine(p, cx + s, cy - s, cx + s, cy + s * 0.4f); g.DrawLine(p, cx + s, cy + s * 0.4f, cx + s * 0.6f, cy + s * 0.4f);
                        }
                        else g.DrawRectangle(p, cx - s, cy - s, s * 2, s * 2);
                    }
                    else { g.DrawLine(p, cx - s, cy - s, cx + s, cy + s); g.DrawLine(p, cx + s, cy - s, cx - s, cy + s); }
                }
            }
        }
    }

    static class Program
    {
        [STAThread]
        static int Main(string[] args)
        {
            string data = null, snap = null, state = "needs";
            int w = 900, h = 540;
            for (int i = 0; i < args.Length; i++)
            {
                if (args[i] == "--data" && i + 1 < args.Length) data = args[++i];
                else if (args[i] == "--snapshot" && i + 1 < args.Length) snap = args[++i];
                else if (args[i] == "--state" && i + 1 < args.Length) state = args[++i];
                else if (args[i] == "--size" && i + 1 < args.Length) { string[] p = args[++i].Split('x'); w = int.Parse(p[0]); h = int.Parse(p[1]); }
            }
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            try
            {
                MainForm f = new MainForm(data, snap != null);
                if (snap != null)
                {
                    f.ForceState(state);
                    using (Bitmap bm = f.Snapshot(w, h)) bm.Save(snap, ImageFormat.Png);
                    return 0;
                }
                f.CheckReady();
                Application.Run(f);
                return 0;
            }
            catch (Exception ex)
            {
                try { File.WriteAllText(Path.Combine(Path.GetTempPath(), "RecompfulJoe2-launcher-error.log"), ex.ToString()); } catch (Exception) { }
                MessageBox.Show("The launcher hit an error:\n\n" + ex.Message, "Recompful Joe 2 Launcher", MessageBoxButtons.OK, MessageBoxIcon.Error);
                return 1;
            }
        }
    }
}
