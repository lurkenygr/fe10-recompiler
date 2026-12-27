#!/usr/bin/env python3
"""
Wii Static Recompiler — Modern Desktop GUI (PyQt6)
Clean dark-slate interface for scanning, lifting, compiling (Linux ELF / Windows .exe),
launching, and inspecting Save States, Cheats & Mods.
"""

import os
import re
import shutil
import sys
from pathlib import Path

from PyQt6.QtCore import QProcess, QProcessEnvironment, QRectF, Qt, QTimer, QUrl
from PyQt6.QtGui import (
    QColor,
    QDesktopServices,
    QFont,
    QIcon,
    QLinearGradient,
    QPainter,
    QPainterPath,
    QPen,
    QPixmap,
    QTextCharFormat,
    QTextCursor,
)
from PyQt6.QtWidgets import (
    QApplication,
    QComboBox,
    QFileDialog,
    QFrame,
    QGridLayout,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QMessageBox,
    QPlainTextEdit,
    QProgressBar,
    QPushButton,
    QTabWidget,
    QVBoxLayout,
    QWidget,
)


PROGRESS_RE = re.compile(r"^\[PROGRESS\s+(\d+)%\]\s*(.*)$")


def resolve_appdir_paths() -> tuple[str, str | None, Path | None]:
    """Resolve `wii_recomp` CLI binary, optional runtime dir, and icon path."""
    appdir = os.environ.get("APPDIR")
    if appdir:
        app_path = Path(appdir)
        cli = app_path / "usr" / "bin" / "wii_recomp"
        rt = app_path / "usr" / "share" / "wii_recomp" / "runtime"
        icon = app_path / "wii-recomp.png"
        if not icon.is_file():
            icon = app_path / "wii-recomp.svg"
        if cli.is_file():
            return str(cli), (str(rt) if rt.is_dir() else None), (icon if icon.is_file() else None)

    script_dir = Path(__file__).resolve().parent
    repo_root = script_dir.parent
    icon_candidates = [
        repo_root / "packaging" / "wii-recomp.svg",
        repo_root / "AppDir" / "wii-recomp.png",
    ]
    icon_path = next((p for p in icon_candidates if p.is_file()), None)

    candidates = [
        repo_root / "build" / "wii_recomp",
        repo_root / "wii_recomp",
        Path.cwd() / "build" / "wii_recomp",
        Path.cwd() / "wii_recomp",
    ]
    for c in candidates:
        if c.is_file() and os.access(c, os.X_OK):
            rt = repo_root / "runtime"
            return str(c), (str(rt) if rt.is_dir() else None), icon_path

    in_path = shutil.which("wii_recomp")
    return (in_path or str(repo_root / "build" / "wii_recomp")), None, icon_path


def make_brand_pixmap(size: int = 44) -> QPixmap:
    """Render a crisp vector emblem via QPainter (no QtSvg plugin required)."""
    pm = QPixmap(size, size)
    pm.fill(Qt.GlobalColor.transparent)
    p = QPainter(pm)
    p.setRenderHint(QPainter.RenderHint.Antialiasing, True)

    grad = QLinearGradient(0, 0, size, size)
    grad.setColorAt(0.0, QColor("#1e2d4f"))
    grad.setColorAt(1.0, QColor("#0b1120"))
    p.setBrush(grad)
    p.setPen(QPen(QColor("#38bdf8"), max(1.2, size * 0.04)))
    rect = QRectF(size * 0.06, size * 0.06, size * 0.88, size * 0.88)
    p.drawRoundedRect(rect, size * 0.24, size * 0.24)

    wave_grad = QLinearGradient(size * 0.18, size * 0.30, size * 0.62, size * 0.72)
    wave_grad.setColorAt(0.0, QColor("#38bdf8"))
    wave_grad.setColorAt(1.0, QColor("#818cf8"))
    w_pen = QPen(wave_grad, max(2.4, size * 0.085), Qt.PenStyle.SolidLine, Qt.PenCapStyle.RoundCap, Qt.PenJoinStyle.RoundJoin)
    p.setPen(w_pen)
    path = QPainterPath()
    path.moveTo(size * 0.21, size * 0.34)
    path.lineTo(size * 0.30, size * 0.68)
    path.lineTo(size * 0.39, size * 0.44)
    path.lineTo(size * 0.48, size * 0.68)
    path.lineTo(size * 0.57, size * 0.34)
    p.drawPath(path)

    arr_pen = QPen(QColor("#34d399"), max(2.2, size * 0.075), Qt.PenStyle.SolidLine, Qt.PenCapStyle.RoundCap, Qt.PenJoinStyle.RoundJoin)
    p.setPen(arr_pen)
    p.drawLine(int(size * 0.63), int(size * 0.51), int(size * 0.80), int(size * 0.51))
    p.drawLine(int(size * 0.73), int(size * 0.42), int(size * 0.81), int(size * 0.51))
    p.drawLine(int(size * 0.73), int(size * 0.60), int(size * 0.81), int(size * 0.51))

    p.end()
    return pm


def detect_wii_dump(path_str: str) -> tuple[str, str, str]:
    """Return (kind, label, detail) inspecting a Wii extracted dump folder or binary."""
    p = Path(path_str.strip()) if path_str.strip() else None
    if not p or not p.exists():
        return "none", "No game selected", "Choose an extracted Wii game folder, .dol, .elf, or .iso."

    if p.is_file():
        if p.suffix.lower() in {".dol", ".elf", ".rel", ".iso", ".wbfs", ".gcm"}:
            size_mb = p.stat().st_size / (1024 * 1024)
            return "ok", f"Detected: {p.name}", f"{p.suffix.upper().lstrip('.')} image  •  {size_mb:.1f} MB"
        return "warn", f"Selected file: {p.name}", "Expected .dol, .elf, .iso, .wbfs, or an extracted Wii folder."

    boot_candidates = [p / "DATA" / "sys" / "boot.bin", p / "sys" / "boot.bin"]
    dol_candidates = [p / "DATA" / "sys" / "main.dol", p / "sys" / "main.dol", p / "main.dol"]
    files_candidates = [p / "DATA" / "files", p / "files"]

    dol = next((c for c in dol_candidates if c.is_file()), None)
    boot = next((c for c in boot_candidates if c.is_file()), None)
    has_files = any(c.is_dir() for c in files_candidates)

    if boot:
        try:
            data = boot.read_bytes()[:0x60]
            game_id = data[:6].decode("ascii", errors="ignore").strip("\x00 ")
            title = data[0x20:0x60].split(b"\x00", 1)[0].decode("utf-8", errors="replace").strip()
            parts = []
            if dol:
                parts.append(f"main.dol ({dol.stat().st_size / (1024 * 1024):.1f} MB)")
            if has_files:
                parts.append("files/ ready")
            detail = "  •  ".join(parts) if parts else "boot.bin found"
            if title or game_id:
                label = f"{title or 'Wii Title'} ({game_id or 'WII'})"
                return ("ok" if dol else "warn"), f"Detected: {label}", detail
        except OSError:
            pass

    if dol:
        detail = f"main.dol ({dol.stat().st_size / (1024 * 1024):.1f} MB)" + ("  •  files/ ready" if has_files else "")
        return "ok", f"Detected Wii DOL in {p.name}", detail

    return "warn", "No main.dol found in folder", "Select a folder containing DATA/sys/main.dol or main.dol."


class WiiRecompilerWindow(QWidget):
    def __init__(self) -> None:
        super().__init__()
        self.setWindowTitle("Wii Static Recompiler — Linux")
        self.setMinimumWidth(780)
        self.resize(860, 620)

        self.cli_path, self.runtime_dir, self.icon_path = resolve_appdir_paths()
        if self.icon_path:
            self.setWindowIcon(QIcon(str(self.icon_path)))
        else:
            self.setWindowIcon(QIcon(make_brand_pixmap(64)))

        self.process: QProcess | None = None
        self.phase = "idle"  # "idle" | "build" | "game"
        self._stdout_buf = ""
        self._stderr_buf = ""

        self._build_ui()
        self._apply_theme()
        self._refresh_detection()
        self._refresh_toolchain_badge()
        self._refresh_qol_tab()
        self._refresh_action_buttons()

    def _build_ui(self) -> None:
        root = QVBoxLayout(self)
        root.setContentsMargins(20, 18, 20, 18)
        root.setSpacing(14)

        # ── Header Bar ────────────────────────────────────────────────────────
        header = QFrame()
        header.setObjectName("headerBar")
        h_layout = QHBoxLayout(header)
        h_layout.setContentsMargins(16, 12, 16, 12)
        h_layout.setSpacing(14)

        logo = QLabel()
        logo.setPixmap(make_brand_pixmap(44))
        logo.setFixedSize(44, 44)
        h_layout.addWidget(logo)

        title_col = QVBoxLayout()
        title_col.setSpacing(2)
        title = QLabel("Wii Static Recompiler")
        title.setObjectName("appTitle")
        subtitle = QLabel("PowerPC 750CL / Broadway  →  Native Linux x86_64")
        subtitle.setObjectName("appSubtitle")
        title_col.addWidget(title)
        title_col.addWidget(subtitle)
        h_layout.addLayout(title_col, 1)

        badges_row = QHBoxLayout()
        badges_row.setSpacing(6)
        for text, obj in (("Linux Edition", "badgeBlue"), ("C++20", "badgeCyan"), ("HD OpenGL", "badgeCyan"), ("QoL Suite", "badgeGreen")):
            b = QLabel(text)
            b.setObjectName(obj)
            badges_row.addWidget(b)
        h_layout.addLayout(badges_row)
        root.addWidget(header)

        # ── Tab Widget ────────────────────────────────────────────────────────
        self.tabs = QTabWidget()
        self.tabs.setObjectName("mainTabs")
        self.tabs.currentChanged.connect(self._on_tab_changed)

        self.tab_build = self._create_build_tab()
        self.tab_qol = self._create_qol_tab()
        self.tab_console = self._create_console_tab()

        self.tabs.addTab(self.tab_build, "Build && Launch")
        self.tabs.addTab(self.tab_qol, "Saves, Cheats && Mods")
        self.tabs.addTab(self.tab_console, "Build Console")
        root.addWidget(self.tabs, 1)

    def _create_build_tab(self) -> QWidget:
        page = QWidget()
        layout = QVBoxLayout(page)
        layout.setContentsMargins(6, 12, 6, 6)
        layout.setSpacing(12)

        # Game Detection Banner
        self.detect_card = QFrame()
        self.detect_card.setObjectName("detectCard")
        d_layout = QHBoxLayout(self.detect_card)
        d_layout.setContentsMargins(14, 10, 14, 10)
        d_layout.setSpacing(10)

        self.detect_dot = QLabel("●")
        self.detect_dot.setObjectName("dotOk")
        d_layout.addWidget(self.detect_dot)

        d_text = QVBoxLayout()
        d_text.setSpacing(1)
        self.detect_title = QLabel("Scanning game folder...")
        self.detect_title.setObjectName("detectTitle")
        self.detect_detail = QLabel("")
        self.detect_detail.setObjectName("detectDetail")
        d_text.addWidget(self.detect_title)
        d_text.addWidget(self.detect_detail)
        d_layout.addLayout(d_text, 1)

        self.detect_pill = QLabel("READY")
        self.detect_pill.setObjectName("pillOk")
        d_layout.addWidget(self.detect_pill)
        layout.addWidget(self.detect_card)

        # Paths Card
        paths_card = QFrame()
        paths_card.setObjectName("card")
        paths_layout = QGridLayout(paths_card)
        paths_layout.setContentsMargins(16, 14, 16, 14)
        paths_layout.setHorizontalSpacing(12)
        paths_layout.setVerticalSpacing(10)

        default_in = self._detect_default_input()
        default_out = str(Path(default_in) / "recomp_output") if default_in else str(Path.home() / "WiiRecompOutput")

        lbl_in = QLabel("Game Dump Folder")
        lbl_in.setObjectName("fieldLabel")
        self.input_edit = QLineEdit(default_in)
        self.input_edit.setPlaceholderText("Folder containing DATA/sys/main.dol or .dol/.elf/.iso...")
        self.input_edit.textChanged.connect(self._refresh_detection)
        btn_in = QPushButton("Browse…")
        btn_in.clicked.connect(self._browse_input)
        paths_layout.addWidget(lbl_in, 0, 0)
        paths_layout.addWidget(self.input_edit, 0, 1)
        paths_layout.addWidget(btn_in, 0, 2)

        lbl_out = QLabel("Output Folder")
        lbl_out.setObjectName("fieldLabel")
        self.output_edit = QLineEdit(default_out)
        self.output_edit.setPlaceholderText("Folder for standalone executable and generated C source...")
        self.output_edit.textChanged.connect(self._on_output_changed)
        btn_out = QPushButton("Browse…")
        btn_out.clicked.connect(self._browse_output)
        paths_layout.addWidget(lbl_out, 1, 0)
        paths_layout.addWidget(self.output_edit, 1, 1)
        paths_layout.addWidget(btn_out, 1, 2)
        paths_layout.setColumnStretch(1, 1)
        layout.addWidget(paths_card)

        # Build Configuration Card
        cfg_card = QFrame()
        cfg_card.setObjectName("card")
        cfg_outer = QVBoxLayout(cfg_card)
        cfg_outer.setContentsMargins(16, 14, 16, 14)
        cfg_outer.setSpacing(10)

        cfg_grid = QGridLayout()
        cfg_grid.setHorizontalSpacing(14)
        cfg_grid.setVerticalSpacing(6)

        lbl_cc = QLabel("Compiler")
        lbl_cc.setObjectName("fieldLabel")
        self.cc_combo = QComboBox()
        self.cc_combo.addItem("GCC", "gcc")
        self.cc_combo.addItem("Clang", "clang")
        self.cc_combo.currentIndexChanged.connect(self._refresh_toolchain_badge)

        lbl_opt = QLabel("Optimization")
        lbl_opt.setObjectName("fieldLabel")
        self.opt_combo = QComboBox()
        self.opt_combo.addItem("-O2 (Recommended)", "-O2")
        self.opt_combo.addItem("-O3 (Max Speed)", "-O3")
        self.opt_combo.addItem("-O1 (Fast Build)", "-O1")

        cfg_grid.addWidget(lbl_cc, 0, 0)
        cfg_grid.addWidget(self.cc_combo, 1, 0)
        cfg_grid.addWidget(lbl_opt, 0, 1)
        cfg_grid.addWidget(self.opt_combo, 1, 1)
        cfg_grid.setColumnStretch(0, 1)
        cfg_grid.setColumnStretch(1, 1)
        cfg_outer.addLayout(cfg_grid)

        self.toolchain_label = QLabel("")
        self.toolchain_label.setObjectName("toolchainInfo")
        cfg_outer.addWidget(self.toolchain_label)
        layout.addWidget(cfg_card)

        # Pipeline Progress Card
        prog_card = QFrame()
        prog_card.setObjectName("card")
        p_layout = QVBoxLayout(prog_card)
        p_layout.setContentsMargins(16, 12, 16, 12)
        p_layout.setSpacing(8)

        stage_row = QHBoxLayout()
        stage_row.setSpacing(8)
        self.stage_pills: list[QLabel] = []
        for idx, label in enumerate(("1. Scan", "2. Lift", "3. Compile", "4. Package")):
            pill = QLabel(label)
            pill.setAlignment(Qt.AlignmentFlag.AlignCenter)
            pill.setObjectName("stageIdle")
            stage_row.addWidget(pill, 1)
            self.stage_pills.append(pill)
        p_layout.addLayout(stage_row)

        self.progress_bar = QProgressBar()
        self.progress_bar.setRange(0, 100)
        self.progress_bar.setValue(0)
        self.progress_bar.setFixedHeight(20)
        p_layout.addWidget(self.progress_bar)

        self.status_label = QLabel("Ready to recompile.")
        self.status_label.setObjectName("statusText")
        p_layout.addWidget(self.status_label)
        layout.addWidget(prog_card)

        # Action Buttons Footer
        self.btn_action = QPushButton("Build Standalone Game")
        self.btn_action.setObjectName("primaryBtn")
        self.btn_action.setMinimumHeight(46)
        self.btn_action.clicked.connect(self._on_primary_clicked)
        layout.addWidget(self.btn_action)

        secondary_row = QHBoxLayout()
        secondary_row.setSpacing(10)
        self.btn_launch = QPushButton("Launch Game")
        self.btn_launch.setObjectName("accentBtn")
        self.btn_launch.setMinimumHeight(36)
        self.btn_launch.clicked.connect(self._on_launch_game)

        self.btn_open_out = QPushButton("Open Output Folder")
        self.btn_open_out.setMinimumHeight(36)
        self.btn_open_out.clicked.connect(self._open_output_folder)

        self.btn_show_console = QPushButton("Show Console")
        self.btn_show_console.setMinimumHeight(36)
        self.btn_show_console.clicked.connect(lambda: self.tabs.setCurrentWidget(self.tab_console))

        secondary_row.addWidget(self.btn_launch, 1)
        secondary_row.addWidget(self.btn_open_out, 1)
        secondary_row.addWidget(self.btn_show_console)
        layout.addLayout(secondary_row)
        layout.addStretch(1)
        return page

    def _create_qol_tab(self) -> QWidget:
        page = QWidget()
        layout = QVBoxLayout(page)
        layout.setContentsMargins(6, 12, 6, 6)
        layout.setSpacing(12)

        intro = QLabel("Inspect and open your output folder's Save States, Gecko Cheats, and Mods directories.")
        intro.setObjectName("detectDetail")
        layout.addWidget(intro)

        cards_row = QHBoxLayout()
        cards_row.setSpacing(12)
        self.qol_stats: dict[str, tuple[QLabel, QLabel, QPushButton]] = {}

        specs = [
            ("savestates", "Save States", "WST1 sparse-page snapshots (8 slots)", "Open savestates/"),
            ("cheats", "Gecko Cheats", "Built-in RFEP01/RFEE01 + custom .txt", "Open cheats/"),
            ("mods", "Mods", "Asset/sys overrides & patch folders", "Open mods/"),
        ]
        for key, heading, desc, btn_txt in specs:
            c = QFrame()
            c.setObjectName("card")
            cl = QVBoxLayout(c)
            cl.setContentsMargins(16, 14, 16, 14)
            cl.setSpacing(6)
            h = QLabel(heading)
            h.setObjectName("cardTitle")
            count = QLabel("0")
            count.setObjectName("metricValue")
            d = QLabel(desc)
            d.setObjectName("detectDetail")
            d.setWordWrap(True)
            btn = QPushButton(btn_txt)
            btn.clicked.connect(lambda _checked=False, sub=key: self._open_qol_subfolder(sub))
            cl.addWidget(h)
            cl.addWidget(count)
            cl.addWidget(d, 1)
            cl.addWidget(btn)
            cards_row.addWidget(c, 1)
            self.qol_stats[key] = (count, d, btn)
        layout.addLayout(cards_row)

        ref_card = QFrame()
        ref_card.setObjectName("card")
        rl = QVBoxLayout(ref_card)
        rl.setContentsMargins(16, 14, 16, 14)
        rl.setSpacing(8)
        rh = QLabel("In-Game QoL & Display Hotkeys")
        rh.setObjectName("cardTitle")
        rl.addWidget(rh)

        grid = QGridLayout()
        grid.setHorizontalSpacing(18)
        grid.setVerticalSpacing(8)
        hotkeys = [
            ("F9 / L1+R1+Options", "Open tabbed QoL Menu (SAVES / CHEATS / MODS / SYSTEM)"),
            ("F5 / F6 / F7", "Quick Save / Cycle Slot / Quick Load (8 slots)"),
            ("F1", "Cycle dynamic controller / keyboard prompt HUD"),
            ("F2 / F3 / F4", "Toggle HD post-processing shader, supersampling & view"),
            ("F11 / Alt+Enter", "Toggle fullscreen presentation"),
        ]
        for row, (k, v) in enumerate(hotkeys):
            kl = QLabel(k)
            kl.setObjectName("keyCap")
            vl = QLabel(v)
            vl.setObjectName("hotkeyDesc")
            grid.addWidget(kl, row, 0)
            grid.addWidget(vl, row, 1)
        grid.setColumnStretch(1, 1)
        rl.addLayout(grid)
        layout.addWidget(ref_card)

        btn_row = QHBoxLayout()
        self.qol_path_label = QLabel("")
        self.qol_path_label.setObjectName("detectDetail")
        btn_refresh = QPushButton("Refresh Counts")
        btn_refresh.clicked.connect(self._refresh_qol_tab)
        btn_row.addWidget(self.qol_path_label, 1)
        btn_row.addWidget(btn_refresh)
        layout.addLayout(btn_row)
        layout.addStretch(1)
        return page

    def _create_console_tab(self) -> QWidget:
        page = QWidget()
        layout = QVBoxLayout(page)
        layout.setContentsMargins(6, 12, 6, 6)
        layout.setSpacing(10)

        top = QHBoxLayout()
        lbl = QLabel("Live Build & Runtime Console")
        lbl.setObjectName("cardTitle")
        btn_copy = QPushButton("Copy Log")
        btn_copy.clicked.connect(lambda: QApplication.clipboard().setText(self.log_box.toPlainText()))
        btn_clear = QPushButton("Clear")
        btn_clear.clicked.connect(lambda: self.log_box.clear())
        top.addWidget(lbl, 1)
        top.addWidget(btn_copy)
        top.addWidget(btn_clear)
        layout.addLayout(top)

        self.log_box = QPlainTextEdit()
        self.log_box.setReadOnly(True)
        self.log_box.setFont(QFont("Monospace", 9))
        self.log_box.setMaximumBlockCount(15000)
        layout.addWidget(self.log_box, 1)
        return page

    def _detect_default_input(self) -> str:
        candidates = [
            Path.cwd(),
            Path(__file__).resolve().parent.parent.parent,
        ]
        for p in candidates:
            if (p / "DATA" / "sys" / "main.dol").is_file() or (p / "main.dol").is_file():
                return str(p)
        return str(Path.home())

    def _apply_theme(self) -> None:
        self.setStyleSheet("""
            QWidget {
                background-color: #0d1117;
                color: #e6edf3;
                font-size: 13px;
            }
            QFrame#headerBar {
                background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #141d2e, stop:1 #111827);
                border: 1px solid #263042;
                border-radius: 12px;
            }
            QLabel#appTitle {
                font-size: 21px;
                font-weight: 700;
                color: #f0f6fc;
                background: transparent;
            }
            QLabel#appSubtitle {
                font-size: 12px;
                color: #8b9bb4;
                background: transparent;
            }
            QLabel#badgeBlue, QLabel#badgeCyan, QLabel#badgeGreen {
                border-radius: 9px;
                padding: 3px 9px;
                font-size: 11px;
                font-weight: 700;
            }
            QLabel#badgeBlue {
                background-color: #162a4a;
                border: 1px solid #2d5aa6;
                color: #79b8ff;
            }
            QLabel#badgeCyan {
                background-color: #102a36;
                border: 1px solid #1e6c88;
                color: #56d4dd;
            }
            QLabel#badgeGreen {
                background-color: #122d20;
                border: 1px solid #246b42;
                color: #56d364;
            }
            QTabWidget#mainTabs::pane {
                border: 1px solid #222c3c;
                border-radius: 10px;
                background-color: #101620;
                top: -1px;
            }
            QTabBar::tab {
                background-color: #151b26;
                border: 1px solid #222c3c;
                border-bottom: none;
                border-top-left-radius: 8px;
                border-top-right-radius: 8px;
                padding: 8px 18px;
                margin-right: 4px;
                color: #8b9bb4;
                font-weight: 600;
            }
            QTabBar::tab:selected {
                background-color: #1b2434;
                color: #79b8ff;
                border-color: #2f4568;
            }
            QTabBar::tab:hover:!selected {
                background-color: #18202e;
                color: #d1d9e6;
            }
            QFrame#card, QFrame#detectCard {
                background-color: #151b26;
                border: 1px solid #263042;
                border-radius: 10px;
            }
            QFrame#detectCard[state="ok"] {
                background-color: #11201b;
                border-color: #23533a;
            }
            QFrame#detectCard[state="warn"] {
                background-color: #211c11;
                border-color: #5c451e;
            }
            QLabel#dotOk { color: #3fb950; font-size: 16px; background: transparent; }
            QLabel#dotWarn { color: #d29922; font-size: 16px; background: transparent; }
            QLabel#dotNone { color: #6e7681; font-size: 16px; background: transparent; }
            QLabel#detectTitle { font-size: 14px; font-weight: 700; color: #f0f6fc; background: transparent; }
            QLabel#detectDetail { font-size: 12px; color: #8b9bb4; background: transparent; }
            QLabel#pillOk {
                background-color: #193828; border: 1px solid #2ea043; color: #56d364;
                border-radius: 8px; padding: 3px 9px; font-size: 11px; font-weight: 700;
            }
            QLabel#pillWarn {
                background-color: #362812; border: 1px solid #9e6a03; color: #e3b341;
                border-radius: 8px; padding: 3px 9px; font-size: 11px; font-weight: 700;
            }
            QLabel#fieldLabel {
                font-size: 12px; font-weight: 600; color: #9fb0c8; background: transparent;
            }
            QLabel#cardTitle {
                font-size: 14px; font-weight: 700; color: #e6edf3; background: transparent;
            }
            QLabel#metricValue {
                font-size: 28px; font-weight: 800; color: #58a6ff; background: transparent;
            }
            QLabel#toolchainInfo {
                font-size: 12px; color: #8b9bb4; background: transparent;
            }
            QLabel#keyCap {
                background-color: #0b0f17;
                border: 1px solid #303b50;
                border-radius: 5px;
                padding: 4px 10px;
                color: #79b8ff;
                font-family: Monospace;
                font-weight: 700;
                font-size: 12px;
            }
            QLabel#hotkeyDesc {
                color: #c9d1d9; background: transparent;
            }
            QLabel#stageIdle {
                background-color: #0d121c; border: 1px solid #242f42; border-radius: 6px;
                padding: 4px 6px; font-size: 11px; font-weight: 600; color: #6f7f98;
            }
            QLabel#stageActive {
                background-color: #142847; border: 1px solid #388bfd; border-radius: 6px;
                padding: 4px 6px; font-size: 11px; font-weight: 700; color: #79b8ff;
            }
            QLabel#stageDone {
                background-color: #132c20; border: 1px solid #2ea043; border-radius: 6px;
                padding: 4px 6px; font-size: 11px; font-weight: 700; color: #56d364;
            }
            QLineEdit, QPlainTextEdit, QComboBox {
                background-color: #0b0f17;
                border: 1px solid #2a3447;
                border-radius: 6px;
                padding: 7px 10px;
                color: #e6edf3;
            }
            QLineEdit:focus, QComboBox:focus {
                border-color: #388bfd;
            }
            QComboBox::drop-down {
                subcontrol-origin: padding;
                subcontrol-position: top right;
                width: 26px;
                border-left: 1px solid #263042;
                border-top-right-radius: 6px;
                border-bottom-right-radius: 6px;
                background-color: #131a26;
            }
            QComboBox::down-arrow {
                image: none;
                width: 0;
                height: 0;
                border-left: 5px solid transparent;
                border-right: 5px solid transparent;
                border-top: 6px solid #79b8ff;
                margin-right: 1px;
            }
            QComboBox QAbstractItemView {
                background-color: #151b26;
                border: 1px solid #2f3b52;
                selection-background-color: #1f6feb;
                selection-color: #ffffff;
                color: #e6edf3;
            }
            QPushButton {
                background-color: #202838;
                border: 1px solid #334057;
                border-radius: 7px;
                padding: 7px 14px;
                font-weight: 600;
                color: #e6edf3;
            }
            QPushButton:hover {
                background-color: #2b364c;
                border-color: #465775;
            }
            QPushButton:disabled {
                background-color: #161c27;
                border-color: #222b3b;
                color: #5a667c;
            }
            QPushButton#primaryBtn {
                background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #1d6ef2, stop:1 #0ea5e9);
                border: 1px solid #38bdf8;
                border-radius: 9px;
                font-size: 15px;
                font-weight: 700;
                color: #ffffff;
            }
            QPushButton#primaryBtn:hover {
                background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #297bff, stop:1 #22b8f5);
            }
            QPushButton#primaryBtn[danger="true"] {
                background: #9e2a2b;
                border-color: #f85149;
            }
            QPushButton#accentBtn {
                background-color: #173326;
                border: 1px solid #2ea043;
                color: #7ee787;
            }
            QPushButton#accentBtn:hover {
                background-color: #1f4433;
            }
            QPushButton#accentBtn:disabled {
                background-color: #161c27;
                border-color: #222b3b;
                color: #5a667c;
            }
            QLabel#statusText {
                color: #9fb0c8;
                font-size: 12px;
                background: transparent;
            }
            QProgressBar {
                background-color: #0b0f17;
                border: 1px solid #2a3447;
                border-radius: 6px;
                text-align: center;
                color: #f0f6fc;
                font-size: 11px;
                font-weight: 700;
            }
            QProgressBar::chunk {
                background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #238636, stop:1 #38bdf8);
                border-radius: 5px;
            }
            QScrollBar:vertical {
                background: #0b0f17;
                width: 10px;
                margin: 0;
            }
            QScrollBar::handle:vertical {
                background: #2d394e;
                border-radius: 5px;
                min-height: 24px;
            }
            QScrollBar::handle:vertical:hover {
                background: #3e4f6b;
            }
            QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
                height: 0;
            }
        """)

    def _set_stage_progress(self, pct: int) -> None:
        thresholds = (25, 55, 85, 100)
        for i, pill in enumerate(self.stage_pills):
            lo = 0 if i == 0 else thresholds[i - 1]
            hi = thresholds[i]
            if pct <= 0:
                state = "stageIdle"
            elif pct >= hi:
                state = "stageDone"
            elif pct > lo:
                state = "stageActive"
            else:
                state = "stageIdle"
            if pill.objectName() != state:
                pill.setObjectName(state)
                pill.style().unpolish(pill)
                pill.style().polish(pill)

    def _refresh_detection(self) -> None:
        kind, title, detail = detect_wii_dump(self.input_edit.text())
        self.detect_title.setText(title)
        self.detect_detail.setText(detail)
        if kind == "ok":
            self.detect_card.setProperty("state", "ok")
            self.detect_dot.setObjectName("dotOk")
            self.detect_pill.setObjectName("pillOk")
            self.detect_pill.setText("VERIFIED")
        elif kind == "warn":
            self.detect_card.setProperty("state", "warn")
            self.detect_dot.setObjectName("dotWarn")
            self.detect_pill.setObjectName("pillWarn")
            self.detect_pill.setText("CHECK PATH")
        else:
            self.detect_card.setProperty("state", "none")
            self.detect_dot.setObjectName("dotNone")
            self.detect_pill.setObjectName("pillWarn")
            self.detect_pill.setText("EMPTY")
        for w in (self.detect_card, self.detect_dot, self.detect_pill):
            w.style().unpolish(w)
            w.style().polish(w)

    def _refresh_toolchain_badge(self) -> None:
        cc_name = self.cc_combo.currentData() or "gcc"
        has_host = shutil.which(cc_name) is not None
        host_txt = f"Host {cc_name.upper()}: {'Ready' if has_host else 'Missing'}"
        self.toolchain_label.setText(f"Toolchain  •  {host_txt}  •  Builds native Linux x86_64 ELF binary")

    def _refresh_qol_tab(self) -> None:
        out_dir = Path(self.output_edit.text().strip()) if self.output_edit.text().strip() else None
        self.qol_path_label.setText(f"Output directory: {out_dir}" if out_dir else "Output directory not set")
        if not out_dir or not out_dir.is_dir():
            for key, (count_lbl, _d, btn) in self.qol_stats.items():
                count_lbl.setText("0")
                btn.setEnabled(False)
            return

        saves_dir = out_dir / "savestates"
        cheats_dir = out_dir / "cheats"
        mods_dir = out_dir / "mods"
        save_cnt = len(list(saves_dir.glob("*.wst"))) if saves_dir.is_dir() else 0
        cheat_cnt = len(list(cheats_dir.glob("*.txt"))) if cheats_dir.is_dir() else 0
        mod_cnt = sum(1 for p in mods_dir.iterdir() if p.is_dir()) if mods_dir.is_dir() else 0

        mapping = {
            "savestates": (save_cnt, saves_dir.is_dir()),
            "cheats": (cheat_cnt, cheats_dir.is_dir()),
            "mods": (mod_cnt, mods_dir.is_dir()),
        }
        for key, (cnt, exists) in mapping.items():
            count_lbl, _d, btn = self.qol_stats[key]
            count_lbl.setText(str(cnt))
            btn.setEnabled(exists)

    def _on_tab_changed(self, _idx: int) -> None:
        if self.tabs.currentWidget() is self.tab_qol:
            self._refresh_qol_tab()

    def _on_output_changed(self) -> None:
        self._refresh_action_buttons()
        self._refresh_qol_tab()

    def _browse_input(self) -> None:
        chosen = QFileDialog.getExistingDirectory(self, "Select Extracted Wii Game Folder", self.input_edit.text())
        if chosen:
            self.input_edit.setText(chosen)

    def _browse_output(self) -> None:
        chosen = QFileDialog.getExistingDirectory(self, "Select Output Folder", self.output_edit.text())
        if chosen:
            self.output_edit.setText(chosen)

    def _open_qol_subfolder(self, sub: str) -> None:
        out_dir = Path(self.output_edit.text().strip()) / sub
        if out_dir.is_dir():
            QDesktopServices.openUrl(QUrl.fromLocalFile(str(out_dir)))

    def _append_log(self, text: str, color: str = "#d8dee9") -> None:
        cursor = self.log_box.textCursor()
        cursor.movePosition(QTextCursor.MoveOperation.End)
        fmt = QTextCharFormat()
        fmt.setForeground(QColor(color))
        cursor.insertText(text + "\n", fmt)
        self.log_box.setTextCursor(cursor)
        self.log_box.ensureCursorVisible()

    def _refresh_action_buttons(self) -> None:
        busy = self.process is not None
        out_text = self.output_edit.text().strip() if hasattr(self, "output_edit") else ""
        out_dir = Path(out_text) if out_text else None
        out_exists = bool(out_dir and out_dir.is_dir())
        exe_exists = bool(out_dir and (out_dir / "recompiled_wii_app").is_file())
        if hasattr(self, "btn_action"):
            if busy and self.phase == "build":
                self.btn_action.setEnabled(True)
                self.btn_action.setProperty("danger", "true")
            else:
                self.btn_action.setEnabled(not busy)
                self.btn_action.setProperty("danger", "false")
            self.btn_action.style().unpolish(self.btn_action)
            self.btn_action.style().polish(self.btn_action)
        if hasattr(self, "btn_open_out"):
            self.btn_open_out.setEnabled((not busy) and out_exists)
        if hasattr(self, "btn_launch"):
            self.btn_launch.setEnabled((not busy) and exe_exists)

    def _open_output_folder(self) -> None:
        out_text = self.output_edit.text().strip()
        if not out_text:
            return
        out_dir = Path(out_text)
        if not out_dir.is_dir():
            QMessageBox.information(self, "Folder Not Found", f"Output folder does not exist yet:\n{out_dir}")
            return
        QDesktopServices.openUrl(QUrl.fromLocalFile(str(out_dir)))

    def _on_primary_clicked(self) -> None:
        if self.process is not None and self.phase == "build":
            self.status_label.setText("Cancelling build...")
            self._append_log("[GUI] Build cancelled by user.", "#e3b341")
            self.process.terminate()
            if not self.process.waitForFinished(2000):
                self.process.kill()
            return
        self._on_build_standalone()

    def _on_launch_game(self) -> None:
        if self.process is not None:
            return
        out_dir = Path(self.output_edit.text().strip())
        exe = out_dir / "recompiled_wii_app"
        if not exe.is_file():
            QMessageBox.warning(self, "Game Not Built", f"No recompiled Linux binary found at:\n{exe}")
            return
        self.phase = "game"
        self.btn_launch.setText("Game Running…")
        self.status_label.setText(f"Running {exe.name}…")
        self._start_process(str(exe), ["--trace"], workdir=str(out_dir))
        self._refresh_action_buttons()

    def _on_build_standalone(self) -> None:
        if self.process is not None:
            return
        in_dir = self.input_edit.text().strip()
        out_dir = self.output_edit.text().strip()
        if not in_dir or not Path(in_dir).exists():
            QMessageBox.warning(self, "Invalid Input Folder", "Please select a valid Extracted Wii Game Folder.")
            return
        if not out_dir:
            QMessageBox.warning(self, "Invalid Output Folder", "Please select a valid Output Folder.")
            return
        if not Path(self.cli_path).is_file() and shutil.which(self.cli_path) is None:
            QMessageBox.critical(self, "Recompiler Missing", f"Could not find `wii_recomp` CLI at:\n{self.cli_path}")
            return

        Path(out_dir).mkdir(parents=True, exist_ok=True)
        cc = self.cc_combo.currentData() or "gcc"
        opt = self.opt_combo.currentData() or "-O2"
        args = [
            "build-all",
            "--input", in_dir,
            "--output", out_dir,
            "--cc", str(cc),
            "--opt", str(opt),
            "--platform", "linux",
        ]
        if self.runtime_dir:
            args.extend(["--runtime-dir", self.runtime_dir])

        self.phase = "build"
        self.btn_action.setText("Cancel Build")
        self.progress_bar.setValue(2)
        self._set_stage_progress(2)
        self.status_label.setText("Analyzing, lifting, and packaging standalone game…")
        self._start_process(self.cli_path, args)
        self._refresh_action_buttons()

    def _start_process(self, program: str, args: list[str], workdir: str | None = None) -> None:
        self._stdout_buf = ""
        self._stderr_buf = ""
        self._append_log(f"$ {program} {' '.join(args)}", "#79b8ff")
        self.process = QProcess(self)
        env = QProcessEnvironment.systemEnvironment()
        for key in ("PYTHONHOME", "PYTHONPATH", "QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH"):
            env.remove(key)
        self.process.setProcessEnvironment(env)
        if workdir:
            self.process.setWorkingDirectory(workdir)
        self.process.readyReadStandardOutput.connect(self._on_stdout)
        self.process.readyReadStandardError.connect(self._on_stderr)
        self.process.finished.connect(self._on_finished)
        self.process.start(program, args)

    def _consume_lines(self, chunk: str, is_err: bool) -> None:
        buf = (self._stderr_buf if is_err else self._stdout_buf) + chunk
        rem = ""
        for ln in buf.splitlines(keepends=True):
            if not (ln.endswith("\n") or ln.endswith("\r")):
                rem = ln
                break
            clean = ln.rstrip("\r\n")
            m = PROGRESS_RE.match(clean)
            if m:
                pct = max(0, min(100, int(m.group(1))))
                stage = m.group(2)
                self.progress_bar.setValue(pct)
                self._set_stage_progress(pct)
                if stage:
                    self.status_label.setText(stage)
            self._append_log(clean, "#ff7b72" if is_err else "#d8dee9")
        if is_err:
            self._stderr_buf = rem
        else:
            self._stdout_buf = rem

    def _on_stdout(self) -> None:
        if self.process:
            self._consume_lines(bytes(self.process.readAllStandardOutput()).decode("utf-8", errors="replace"), False)

    def _on_stderr(self) -> None:
        if self.process:
            self._consume_lines(bytes(self.process.readAllStandardError()).decode("utf-8", errors="replace"), True)

    def _on_finished(self, exit_code: int, _status: QProcess.ExitStatus) -> None:
        if self._stdout_buf:
            self._append_log(self._stdout_buf, "#d8dee9")
        if self._stderr_buf:
            self._append_log(self._stderr_buf, "#ff7b72")
        self._stdout_buf = ""
        self._stderr_buf = ""
        self.process = None

        if self.phase == "build":
            self.phase = "idle"
            self.btn_action.setText("Build Standalone Game")
            if exit_code == 0:
                out_dir = Path(self.output_edit.text().strip())
                exe = out_dir / "recompiled_wii_app"
                if exe.is_file():
                    self.progress_bar.setValue(100)
                    self._set_stage_progress(100)
                    self.status_label.setText(f"Build complete! Packaged in: {out_dir}")
                    self._append_log(f"[GUI] Build complete! Standalone game packaged in: {out_dir}", "#56d364")
                    self._refresh_qol_tab()
                    self._refresh_action_buttons()
                    return
            self.status_label.setText(f"Build stopped or failed (exit {exit_code})")
            self._set_stage_progress(0)
            self._refresh_action_buttons()
            self.tabs.setCurrentWidget(self.tab_console)
            QMessageBox.critical(self, "Build Failed", "Compilation failed or was cancelled. Check the Build Console for details.")
        else:
            self.phase = "idle"
            self.btn_action.setText("Build Standalone Game")
            self.btn_launch.setText("Launch Game")
            self.status_label.setText(f"Game exited (code {exit_code})")
            self._refresh_qol_tab()
            self._refresh_action_buttons()


def main() -> int:
    raw_args = sys.argv[1:]
    smoke = "--smoke-test" in raw_args
    shot_dir: Path | None = None
    qt_args = [sys.argv[0]]
    i = 0
    while i < len(raw_args):
        if raw_args[i] == "--smoke-test":
            i += 1
        elif raw_args[i] == "--screenshot-dir" and i + 1 < len(raw_args):
            shot_dir = Path(raw_args[i + 1])
            i += 2
        else:
            qt_args.append(raw_args[i])
            i += 1

    app = QApplication(qt_args)
    app.setStyle("Fusion")
    win = WiiRecompilerWindow()
    win.show()

    if shot_dir is not None:
        shot_dir.mkdir(parents=True, exist_ok=True)

        def capture_step_1() -> None:
            win.tabs.setCurrentIndex(0)
            QApplication.processEvents()
            win.grab().save(str(shot_dir / "gui_linux_build.png"))
            win.tabs.setCurrentIndex(1)
            QApplication.processEvents()
            QTimer.singleShot(120, capture_step_2)

        def capture_step_2() -> None:
            QApplication.processEvents()
            win.grab().save(str(shot_dir / "gui_linux_qol.png"))
            print(f"GUI_SHOTS_OK dir={shot_dir}")
            if smoke:
                app.quit()

        QTimer.singleShot(180, capture_step_1)

    if smoke:
        assert win.btn_action.text() == "Build Standalone Game", win.btn_action.text()
        assert win.btn_open_out.text() == "Open Output Folder"
        assert win.btn_launch.text() == "Launch Game"
        print(f"GUI_SMOKE_OK cli={win.cli_path} runtime={win.runtime_dir} btn={win.btn_action.text()}")
        if shot_dir is None:
            QTimer.singleShot(50, app.quit)

    return app.exec()


if __name__ == "__main__":
    sys.exit(main())
