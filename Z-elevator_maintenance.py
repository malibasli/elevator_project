#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
STM32F411 Akıllı Asansör - TEKNİK SERVİS / UZAKTAN MÜDAHALE PANELİ (Master GUI)

Gerekli kütüphaneler:
    pip install pyserial matplotlib openpyxl

Haberleşme protokolü (ASCII, CRLF sonlandırmalı) - firmware ile birebir:
    GET,STATUS -> STATUS,<kat>,<yuk_kg>,<vref_V>,<durum>
    GET,LOG    -> LOG,<son_kat>,<sefer>,<alarm>
    CALL,<0..3>-> OK | ERR,OVERLOAD | ERR,LOCKED
    STOP       -> OK
    CLR        -> OK | ERR,LOCKED

Not: Firmware PC 3 sn sessiz kalırsa kabini kilitler. Bu yüzden panel her 150 ms'de
bir GET,STATUS göndererek hem veri alır hem de "heartbeat" görevi görür.
"""

import queue
import sys
import threading
import time
from collections import deque
from datetime import datetime
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

try:
    import serial
    import serial.tools.list_ports
except ImportError:
    print("HATA: 'pyserial' bulunamadı. Kurulum: pip install pyserial")
    sys.exit(1)

try:
    import matplotlib
    matplotlib.use("TkAgg")
    from matplotlib.backends.backend_tkagg import FigureCanvasTkAgg
    from matplotlib.figure import Figure
except ImportError:
    print("HATA: 'matplotlib' bulunamadı. Kurulum: pip install matplotlib")
    sys.exit(1)

try:
    from openpyxl import Workbook
    from openpyxl.chart import Reference, ScatterChart, Series
    from openpyxl.styles import Alignment, Border, Font, PatternFill, Side
    from openpyxl.utils import get_column_letter
    OPENPYXL_OK = True
except ImportError:
    OPENPYXL_OK = False

# ----------------------------------------------------------------------------
# SABİTLER (firmware ile aynı değerler)
# ----------------------------------------------------------------------------
HEAVY_KG, OVER_KG, HYST_KG = 200, 450, 5
VREF_LIGHT, VREF_HEAVY, VREF_OVER = 3.00, 1.50, 0.00
SEC_PER_FLOOR = {"LIGHT": 1.0, "HEAVY": 2.0}      # EL_STEP_LIGHT/HEAVY'den (100 / 200 tick)
CLASS_LABEL = {"LIGHT": "HAFİF", "HEAVY": "AĞIR", "OVER": "AŞIRI"}

FAULTS = ("FAULT_OPEN", "FAULT_SHORT")
LOCKISH = ("LOCKED",) + FAULTS
BLINK_STATES = ("OVERLOAD", "LOCKED") + FAULTS
STATE_TR = {"IDLE": "Beklemede", "DOOR": "Kapı açık", "OVERLOAD": "Aşırı yük",
            "LOCKED": "Acil stop kilidi", "FAULT_OPEN": "Sensör arızası (kablo kopuk)",
            "FAULT_SHORT": "Sensör arızası (kısa devre)", "OFFLINE": "Bağlantı yok"}

# ----------------------------------------------------------------------------
# RENK PALETİ (koyu teknik panel; LED renkleri donanımla eşleşir)
# ----------------------------------------------------------------------------
FONT = "Segoe UI"
MONO = "Consolas"
BG, PANEL, PANEL2, BORDER = "#222c3d", "#2d3a52", "#3a4a69", "#4a5d82"
TOPBAR = "#18202f"
TEXT, MUTED, ACCENT = "#f1f5fb", "#aebbd3", "#60a5fa"
PLOT_BG = "#243148"

LED_UP, LED_DOWN, LED_DOOR, LED_ALARM = "#22c55e", "#22c55e", "#f59e0b", "#ef4444"
C_IDLE, C_OFFLINE, C_UNKNOWN_DIR, C_FAULT = "#0d9488", "#475569", "#06b6d4", "#be123c"
C_OK, C_WARN, C_ERR = "#4ade80", "#fbbf24", "#f87171"
CLASS_COLOR = {"LIGHT": "#22c55e", "HEAVY": "#f59e0b", "OVER": "#ef4444"}


def shade(hexc, f):
    r, g, b = int(hexc[1:3], 16), int(hexc[3:5], 16), int(hexc[5:7], 16)
    return "#%02x%02x%02x" % (min(255, int(r * f)), min(255, int(g * f)), min(255, int(b * f)))


def mix(c1, c2, t):
    a = [int(c1[i:i + 2], 16) for i in (1, 3, 5)]
    b = [int(c2[i:i + 2], 16) for i in (1, 3, 5)]
    return "#%02x%02x%02x" % tuple(int(a[i] * (1 - t) + b[i] * t) for i in range(3))


class LoadClassifier:
    """Firmware'deki histerezisli yük sınıflandırmasının aynısı (kg -> sınıf)."""

    def __init__(self):
        self.cls = "LIGHT"

    def update(self, kg):
        c = self.cls
        if c == "LIGHT":
            if kg > OVER_KG:
                c = "OVER"
            elif kg >= HEAVY_KG:
                c = "HEAVY"
        elif c == "HEAVY":
            if kg > OVER_KG:
                c = "OVER"
            elif kg + HYST_KG < HEAVY_KG:
                c = "LIGHT"
        else:
            if kg + HYST_KG <= OVER_KG:
                c = "HEAVY" if kg >= HEAVY_KG else "LIGHT"
        self.cls = c
        return c


# ----------------------------------------------------------------------------
# ANA UYGULAMA
# ----------------------------------------------------------------------------
class ServicePanel:
    POLL_S = 0.06
    TIMEOUT_S = 0.25
    MAX_TIMEOUTS = 8
    WINDOW_S = 30.0
    MAX_TREE_ROWS = 600

    def __init__(self, root):
        self.root = root
        root.title("Asansör Teknik Servis Paneli - Uzaktan Müdahale İstasyonu")
        root.geometry("1500x900")
        root.minsize(1300, 800)
        root.configure(bg=BG)

        # seri / thread
        self.ser = None
        self.worker = None
        self.stop_evt = threading.Event()
        self.cmd_q = queue.Queue()
        self.ui_q = queue.Queue()
        self.port_name = ""
        self.tx = self.rx = self.err = 0
        self.ui_to_streak = 0
        self.evt_ok = True
        self.evt_seen = False

        # oturum
        self.session_t0 = None
        self.session_start = None
        self.last_rx = None
        self.last_rtt = None
        self.last_stop_sent = 0.0
        self.last_auto_log = 0.0

        # veri
        self.cur = dict(floor=0, load=0, vref=0.0, state="OFFLINE")
        self.cur_valid = False
        self.load_cls = LoadClassifier()
        self.events = []
        self.telemetry = deque(maxlen=100000)
        self.bb_reads = []
        self.bb_last = None

        # yön tahmini / animasyon
        self.dir = 0
        self.trip_dir = 0
        self.last_trip_dir = 0
        self.gui_targets = []
        self.progress = 0.0
        self.blink = False
        self._anim_n = 0

        # grafik verisi
        self.h_t = deque(maxlen=2500)
        self.h_load = deque(maxlen=2500)
        self.h_vref = deque(maxlen=2500)
        self.plot_dirty = False
        self.last_plot = 0.0

        self._setup_style()
        self._build_ui()
        self._refresh_ports()
        self._refresh_all()
        self._pump()
        self._anim_loop()
        root.protocol("WM_DELETE_WINDOW", self._on_close)

    # ------------------------------------------------------------------ STİL
    def _setup_style(self):
        st = ttk.Style()
        try:
            st.theme_use("clam")
        except tk.TclError:
            pass
        st.configure("Treeview", background=PLOT_BG, fieldbackground=PLOT_BG, foreground=TEXT,
                     rowheight=24, borderwidth=0, font=(FONT, 9))
        st.configure("Treeview.Heading", background=PANEL2, foreground=TEXT,
                     font=(FONT, 9, "bold"), relief="flat")
        st.map("Treeview", background=[("selected", "#1d4ed8")])
        st.configure("TCombobox", fieldbackground=PANEL2, background=PANEL2, foreground=TEXT,
                     arrowcolor=TEXT, bordercolor=BORDER)
        st.map("TCombobox", fieldbackground=[("readonly", PANEL2)], foreground=[("readonly", TEXT)])
        st.configure("Vertical.TScrollbar", background=PANEL2, troughcolor=PLOT_BG,
                     bordercolor=PLOT_BG, arrowcolor=MUTED)
        self.root.option_add("*TCombobox*Listbox.background", PANEL2)
        self.root.option_add("*TCombobox*Listbox.foreground", TEXT)

    # ------------------------------------------------------------------ UI
    def _card(self, parent, title):
        outer = tk.Frame(parent, bg=PANEL, highlightbackground=BORDER, highlightthickness=1)
        tk.Label(outer, text=title, bg=PANEL, fg=MUTED, font=(FONT, 8, "bold"),
                 anchor="w").pack(fill=tk.X, padx=10, pady=(7, 0))
        inner = tk.Frame(outer, bg=PANEL)
        inner.pack(fill=tk.BOTH, expand=True, padx=10, pady=(3, 10))
        return outer, inner

    def _btn(self, parent, text, cmd, bg, fg="white", font_size=10, pady=7):
        return tk.Button(parent, text=text, command=cmd, bg=bg, fg=fg, activebackground=shade(bg, 1.2),
                         activeforeground=fg, relief=tk.FLAT, bd=0, cursor="hand2",
                         disabledforeground="#64748b", font=(FONT, font_size, "bold"), pady=pady)

    def _build_ui(self):
        self._build_topbar()
        body = tk.Frame(self.root, bg=BG)
        body.pack(fill=tk.BOTH, expand=True, padx=10, pady=(0, 10))

        left = tk.Frame(body, bg=BG, width=330)
        left.pack(side=tk.LEFT, fill=tk.Y)
        left.pack_propagate(False)
        right = tk.Frame(body, bg=BG, width=330)
        right.pack(side=tk.RIGHT, fill=tk.Y)
        right.pack_propagate(False)
        center = tk.Frame(body, bg=BG)
        center.pack(side=tk.LEFT, fill=tk.BOTH, expand=True, padx=10)

        self._build_left(left)
        self._build_right(right)
        self._build_center(center)

    # ---- üst bar
    def _build_topbar(self):
        bar = tk.Frame(self.root, bg=TOPBAR, highlightbackground=BORDER, highlightthickness=1)
        bar.pack(fill=tk.X, padx=10, pady=10)
        tk.Label(bar, text="⚙  ASANSÖR TEKNİK SERVİS PANELİ", bg=TOPBAR, fg=TEXT,
                 font=(FONT, 13, "bold")).pack(side=tk.LEFT, padx=14, pady=10)
        tk.Label(bar, text="Uzaktan Müdahale İstasyonu", bg=TOPBAR, fg=MUTED,
                 font=(FONT, 9)).pack(side=tk.LEFT, padx=(0, 24))

        tk.Label(bar, text="Port:", bg=TOPBAR, fg=MUTED, font=(FONT, 9)).pack(side=tk.LEFT)
        self.port_var = tk.StringVar()
        self.port_combo = ttk.Combobox(bar, textvariable=self.port_var, width=34, state="readonly")
        self.port_combo.pack(side=tk.LEFT, padx=6)
        self._btn(bar, "Yenile", self._refresh_ports, "#4a5d82", pady=3).pack(side=tk.LEFT, padx=3)
        self.btn_connect = self._btn(bar, "Bağlan", self._toggle_connection, "#16a34a", pady=3)
        self.btn_connect.pack(side=tk.LEFT, padx=6)

        self.lbl_clock = tk.Label(bar, text="", bg=TOPBAR, fg=MUTED, font=(MONO, 11))
        self.lbl_clock.pack(side=tk.RIGHT, padx=14)
        hb = tk.Frame(bar, bg=TOPBAR)
        hb.pack(side=tk.RIGHT, padx=10)
        self.hb_dot = tk.Canvas(hb, width=16, height=16, bg=TOPBAR, highlightthickness=0)
        self.hb_dot.pack(side=tk.LEFT)
        self.hb_item = self.hb_dot.create_oval(2, 2, 14, 14, fill=C_OFFLINE, outline="")
        self.lbl_hb_top = tk.Label(hb, text="BAĞLI DEĞİL", bg=TOPBAR, fg=MUTED,
                                   font=(FONT, 9, "bold"))
        self.lbl_hb_top.pack(side=tk.LEFT, padx=6)

    # ---- sol kolon: durum + metrikler + kuyu
    def _build_left(self, parent):
        c1, i1 = self._card(parent, "SİSTEM DURUMU")
        c1.pack(fill=tk.X)
        self.banner = tk.Label(i1, text="BAĞLANTI YOK", bg=C_OFFLINE, fg="white",
                               font=(FONT, 15, "bold"), pady=12)
        self.banner.pack(fill=tk.X)
        self.lbl_sentence = tk.Label(i1, text="", bg=PANEL, fg=TEXT, font=(FONT, 10),
                                     wraplength=290, justify="left", anchor="w", height=4)
        self.lbl_sentence.pack(fill=tk.X, pady=(8, 2))
        self.led_canvas = tk.Canvas(i1, height=64, bg=PANEL, highlightthickness=0)
        self.led_canvas.pack(fill=tk.X)
        self.led_canvas.bind("<Configure>", lambda e: self._draw_leds())

        c2, i2 = self._card(parent, "CANLI ÖLÇÜMLER")
        c2.pack(fill=tk.X, pady=8)
        i2.columnconfigure(0, weight=1)
        i2.columnconfigure(1, weight=1)
        self.val_floor = self._tile(i2, "KAT GÖSTERGESİ", "-", 0, 0, MONO, 26, "#ff5a4d")
        self.val_load = self._tile(i2, "KABİN YÜKÜ", "0 kg", 0, 1, MONO, 16, TEXT)
        self.val_vref = self._tile(i2, "HIZ REFERANSI", "0.00 V", 1, 0, MONO, 16, TEXT)
        self.val_cls = self._tile(i2, "YÜK SINIFI", "-", 1, 1, FONT, 14, TEXT)

        c3, i3 = self._card(parent, "KUYU GÖRÜNÜMÜ")
        c3.pack(fill=tk.BOTH, expand=True)
        self.shaft = tk.Canvas(i3, bg=PLOT_BG, highlightthickness=0)
        self.shaft.pack(fill=tk.BOTH, expand=True)
        self.shaft.bind("<Configure>", lambda e: self._draw_shaft())

    def _tile(self, parent, title, init, r, c, font, size, color):
        f = tk.Frame(parent, bg=PANEL2, highlightbackground=BORDER, highlightthickness=1)
        f.grid(row=r, column=c, sticky="nsew", padx=3, pady=3)
        tk.Label(f, text=title, bg=PANEL2, fg=MUTED, font=(FONT, 7, "bold")).pack(pady=(6, 0))
        lbl = tk.Label(f, text=init, bg=PANEL2, fg=color, font=(font, size, "bold"))
        lbl.pack(pady=(2, 8))
        return lbl

    # ---- sağ kolon: kontrol + kara kutu + bağlantı sağlığı
    def _build_right(self, parent):
        c1, i1 = self._card(parent, "UZAKTAN KAT ÇAĞRISI")
        c1.pack(fill=tk.X)
        row = tk.Frame(i1, bg=PANEL)
        row.pack(fill=tk.X)
        self.floor_btns = []
        for f in range(4):
            b = self._btn(row, f"KAT {f}", lambda fl=f: self._call_floor(fl), "#42557a", pady=10)
            b.pack(side=tk.LEFT, fill=tk.X, expand=True, padx=2)
            self.floor_btns.append(b)
        row2 = tk.Frame(i1, bg=PANEL)
        row2.pack(fill=tk.X, pady=(6, 0))
        self.btn_up1 = self._btn(row2, "▲ Bir üst kat", lambda: self._step_floor(+1), "#2c5446", C_OK, 9, 5)
        self.btn_up1.pack(side=tk.LEFT, fill=tk.X, expand=True, padx=2)
        self.btn_dn1 = self._btn(row2, "▼ Bir alt kat", lambda: self._step_floor(-1), "#2c4a78", "#93c5fd", 9, 5)
        self.btn_dn1.pack(side=tk.LEFT, fill=tk.X, expand=True, padx=2)

        c2, i2 = self._card(parent, "EMNİYET KONTROLÜ")
        c2.pack(fill=tk.X, pady=8)
        self.btn_stop = self._btn(i2, "⛔  ACİL STOP", self._do_stop, "#dc2626", font_size=12, pady=12)
        self.btn_stop.pack(fill=tk.X)
        self.btn_clr = self._btn(i2, "🔓  KİLİDİ KALDIR", self._do_clr, "#0d9488", font_size=10, pady=8)
        self.btn_clr.pack(fill=tk.X, pady=(6, 0))
        self.lbl_feedback = tk.Label(i2, text="Uyarılar ve bilgiler burada görünür.", bg=PANEL2, fg=TEXT,
                                     font=(FONT, 9, "bold"), wraplength=285, justify="left",
                                     padx=8, pady=8, anchor="w", height=4)
        self.lbl_feedback.pack(fill=tk.X, pady=(8, 0))

        c3, i3 = self._card(parent, "KARA KUTU")
        c3.pack(fill=tk.X)
        self.bb_floor = self._kv(i3, "Son kayıtlı kat")
        self.bb_trips = self._kv(i3, "Toplam sefer")
        self.bb_alarms = self._kv(i3, "Toplam alarm")
        self.bb_time = self._kv(i3, "Son okuma")
        self._btn(i3, "Kara Kutuyu Oku", lambda: self._send("GET,LOG", "user"),
                  "#4f46e5", pady=6).pack(fill=tk.X, pady=(6, 0))

        c4, i4 = self._card(parent, "BAĞLANTI")
        c4.pack(fill=tk.BOTH, expand=True, pady=(8, 0))
        self.h_last = self._kv(i4, "Durum")
        self.h_sess = self._kv(i4, "Oturum süresi")
        tk.Label(i4, text="Bağlantı kesilirse kabin güvenlik için kilitlenir.",
                 bg=PANEL, fg=MUTED, font=(FONT, 8), justify="left", wraplength=290,
                 anchor="w").pack(fill=tk.X, pady=(6, 0))

    def _kv(self, parent, key):
        r = tk.Frame(parent, bg=PANEL)
        r.pack(fill=tk.X, pady=2)
        tk.Label(r, text=key, bg=PANEL, fg=MUTED, font=(FONT, 9)).pack(side=tk.LEFT)
        v = tk.Label(r, text="-", bg=PANEL, fg=TEXT, font=(MONO, 10, "bold"))
        v.pack(side=tk.RIGHT)
        return v

    # ---- orta kolon: iki grafik yan yana + olay günlüğü
    def _build_center(self, parent):
        gc, gi = self._card(parent, "CANLI GRAFİKLER  (son 30 sn)")
        gc.pack(fill=tk.BOTH, expand=True)
        gi.columnconfigure(0, weight=1, uniform="g")
        gi.columnconfigure(1, weight=1, uniform="g")
        gi.rowconfigure(0, weight=1)
        lf = tk.Frame(gi, bg=PANEL)
        lf.grid(row=0, column=0, sticky="nsew", padx=(0, 4))
        rf = tk.Frame(gi, bg=PANEL)
        rf.grid(row=0, column=1, sticky="nsew", padx=(4, 0))

        self.fig_l, self.ax_l, self.cv_l = self._make_plot(lf)
        self.ax_l.set_ylim(-20, 640)
        self.ax_l.set_ylabel("Yük (kg)", color=MUTED, fontsize=9)
        self.ax_l.axhspan(0, HEAVY_KG, color="#22c55e", alpha=0.07)
        self.ax_l.axhspan(HEAVY_KG, OVER_KG, color="#f59e0b", alpha=0.08)
        self.ax_l.axhspan(OVER_KG, 640, color="#ef4444", alpha=0.10)
        self.ax_l.axhline(HEAVY_KG, color="#f59e0b", ls=":", lw=1.1)
        self.ax_l.axhline(OVER_KG, color="#ef4444", ls="--", lw=1.1)
        self.ax_l.text(0.01, HEAVY_KG + 8, "Ağır yük 200 kg", color="#f59e0b", fontsize=7.5,
                       transform=self.ax_l.get_yaxis_transform())
        self.ax_l.text(0.01, OVER_KG + 8, "Aşırı yük 450 kg", color="#ef4444", fontsize=7.5,
                       transform=self.ax_l.get_yaxis_transform())
        self.line_l, = self.ax_l.plot([], [], color="#38bdf8", lw=2.0)
        self.fill_l = self.fill_r = None
        self.ph_l = self.ax_l.text(0.5, 0.5, "Bağlantı bekleniyor…\nVeri akışı bağlanınca başlar",
                                   color=MUTED, ha="center", va="center", fontsize=10,
                                   transform=self.ax_l.transAxes)

        self.fig_r, self.ax_r, self.cv_r = self._make_plot(rf)
        self.ax_r.set_ylim(-0.25, 3.7)
        self.ax_r.set_ylabel("Hız referansı (V)", color=MUTED, fontsize=9)
        self.ax_r.axhline(VREF_LIGHT, color="#22c55e", ls=":", lw=1.1)
        self.ax_r.axhline(VREF_HEAVY, color="#f59e0b", ls=":", lw=1.1)
        self.ax_r.axhline(0.0, color="#ef4444", ls=":", lw=1.1)
        self.ax_r.text(0.01, 3.08, "Hafif 3.00 V", color="#22c55e", fontsize=7.5,
                       transform=self.ax_r.get_yaxis_transform())
        self.ax_r.text(0.01, 1.58, "Ağır 1.50 V", color="#f59e0b", fontsize=7.5,
                       transform=self.ax_r.get_yaxis_transform())
        self.ax_r.text(0.01, 0.08, "Kilit / duruş 0 V", color="#ef4444", fontsize=7.5,
                       transform=self.ax_r.get_yaxis_transform())
        self.line_r, = self.ax_r.plot([], [], color="#a78bfa", lw=2.0, drawstyle="steps-post")
        self.ph_r = self.ax_r.text(0.5, 0.5, "Bağlantı bekleniyor…\nVeri akışı bağlanınca başlar",
                                   color=MUTED, ha="center", va="center", fontsize=10,
                                   transform=self.ax_r.transAxes)
        self._set_plot_titles(None, None)
        self.cv_l.draw()
        self.cv_r.draw()

        lc, li = self._card(parent, "OLAY GÜNLÜĞÜ")
        lc.pack(fill=tk.BOTH, pady=(10, 0))
        tools = tk.Frame(li, bg=PANEL)
        tools.pack(fill=tk.X, pady=(0, 6))
        self._btn(tools, "⬇  Excel'e Aktar (.xlsx)", self._export_excel, "#2563eb", pady=4,
                  font_size=9).pack(side=tk.LEFT)
        self._btn(tools, "Günlüğü Temizle", self._clear_log, "#4a5d82", pady=4,
                  font_size=9).pack(side=tk.LEFT, padx=8)
        self.lbl_evcount = tk.Label(tools, text="0 olay", bg=PANEL, fg=MUTED, font=(FONT, 9))
        self.lbl_evcount.pack(side=tk.RIGHT)

        tf = tk.Frame(li, bg=PANEL)
        tf.pack(fill=tk.BOTH, expand=True)
        self.tree = ttk.Treeview(tf, columns=("saat", "kat", "olay"), show="headings", height=9)
        self.tree.heading("saat", text="Saat")
        self.tree.heading("kat", text="Kategori")
        self.tree.heading("olay", text="Olay")
        self.tree.column("saat", width=80, anchor="center", stretch=False)
        self.tree.column("kat", width=110, anchor="w", stretch=False)
        self.tree.column("olay", width=600, anchor="w")
        sb = ttk.Scrollbar(tf, orient="vertical", command=self.tree.yview)
        self.tree.configure(yscrollcommand=sb.set)
        self.tree.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)
        sb.pack(side=tk.RIGHT, fill=tk.Y)
        self.tree.tag_configure("Bilgi", foreground=TEXT)
        self.tree.tag_configure("Uyarı", foreground="#fcd34d", background="#4a4122")
        self.tree.tag_configure("Alarm", foreground="#fca5a5", background="#57303c")

    def _make_plot(self, parent):
        fig = Figure(figsize=(4, 3), dpi=96, facecolor=PANEL)
        ax = fig.add_subplot(111)
        fig.subplots_adjust(left=0.13, right=0.97, top=0.88, bottom=0.14)
        ax.set_facecolor(PLOT_BG)
        ax.tick_params(colors=MUTED, labelsize=8)
        for sp in ax.spines.values():
            sp.set_color(BORDER)
        ax.grid(True, color=BORDER, ls="--", lw=0.6, alpha=0.7)
        ax.set_xlim(0, self.WINDOW_S)
        ax.set_xlabel("Oturum süresi (s)", color=MUTED, fontsize=8)
        cv = FigureCanvasTkAgg(fig, master=parent)
        cv.get_tk_widget().pack(fill=tk.BOTH, expand=True)
        return fig, ax, cv

    def _set_plot_titles(self, kg, v):
        a = "KABİN YÜKÜ" + (f"   •   {kg} kg" if kg is not None else "")
        b = "HIZ REFERANSI" + (f"   •   {v:.2f} V" if v is not None else "")
        self.ax_l.set_title(a, color=TEXT, fontsize=10, fontweight="bold", loc="left")
        self.ax_r.set_title(b, color=TEXT, fontsize=10, fontweight="bold", loc="left")

    # ------------------------------------------------------------ PORT / BAĞLANTI
    @property
    def connected(self):
        return self.ser is not None and self.ser.is_open

    def _refresh_ports(self):
        ports = serial.tools.list_ports.comports()
        items, idx = [], 0
        for i, p in enumerate(ports):
            items.append(f"{p.device} - {p.description}")
            if p.vid == 0x0483 or "STM" in (p.description or "").upper():
                idx = i
        self.port_combo["values"] = items
        if items:
            self.port_combo.current(idx)
        else:
            self.port_var.set("")

    def _toggle_connection(self):
        if self.connected:
            self._disconnect("Kullanıcı bağlantıyı kesti.")
        else:
            self._connect()

    def _connect(self):
        sel = self.port_var.get().strip()
        if not sel:
            messagebox.showwarning("Port seçilmedi", "Lütfen listeden bir COM portu seçin.")
            return
        name = sel.split(" - ")[0].strip()
        try:
            ser = serial.Serial(port=name, baudrate=115200, timeout=self.TIMEOUT_S,
                                write_timeout=self.TIMEOUT_S)
            ser.reset_input_buffer()
            ser.reset_output_buffer()
        except serial.SerialException as exc:
            messagebox.showerror("Bağlantı hatası", f"{name} açılamadı:\n{exc}")
            return

        self.ser, self.port_name = ser, name
        self.session_t0 = time.monotonic()
        self.session_start = datetime.now()
        self.tx = self.rx = self.err = 0
        self.ui_to_streak = 0
        self.evt_ok = True
        self.evt_seen = False
        self.last_rx = self.last_rtt = None
        self.cur_valid = False
        self.load_cls = LoadClassifier()
        self.dir = self.trip_dir = self.last_trip_dir = 0
        self.gui_targets.clear()
        self.progress = 0.0
        for d in (self.h_t, self.h_load, self.h_vref):
            d.clear()
        self.line_l.set_data([], [])
        self.line_r.set_data([], [])
        self.ax_l.set_xlim(0, self.WINDOW_S)
        self.ax_r.set_xlim(0, self.WINDOW_S)
        self.ph_l.set_visible(False)
        self.ph_r.set_visible(False)
        self.cv_l.draw_idle()
        self.cv_r.draw_idle()
        while not self.cmd_q.empty():
            self.cmd_q.get_nowait()

        self.stop_evt = threading.Event()
        self.worker = threading.Thread(target=self._serial_worker, args=(ser, self.stop_evt), daemon=True)
        self.worker.start()

        self.btn_connect.configure(text="Bağlantıyı Kes", bg="#dc2626", activebackground="#b91c1c")
        self.add_event("Bağlantı", f"{name} bağlantısı kuruldu.", "Bilgi")
        self.cmd_q.put(("GET,LOG", "connect"))
        self._refresh_all()

    def _disconnect(self, reason):
        if self.ser is None:
            return
        self.stop_evt.set()
        ser, self.ser = self.ser, None
        if self.worker and self.worker.is_alive():
            self.worker.join(timeout=0.6)
        try:
            ser.close()
        except Exception:
            pass
        lvl = "Bilgi" if reason.startswith("Kullanıcı") else "Alarm"
        self.add_event("Bağlantı", f"Bağlantı sonlandı: {reason}", lvl)
        self.cur = dict(self.cur, state="OFFLINE")
        self.cur_valid = False
        self.dir = self.trip_dir = 0
        self.progress = 0.0
        self.gui_targets.clear()
        self.btn_connect.configure(text="Bağlan", bg="#16a34a", activebackground="#15803d")
        self.ph_l.set_visible(False)
        self._refresh_all()

    def _serial_worker(self, ser, stop_evt):
        next_poll = time.monotonic()
        streak = 0
        poll_n = 0
        while not stop_evt.is_set():
            try:
                cmd, src = self.cmd_q.get(timeout=0.02)
            except queue.Empty:
                now = time.monotonic()
                if now < next_poll:
                    continue
                cmd, src = "GET,STATUS", "poll"
                next_poll = now + self.POLL_S
                poll_n += 1
                if poll_n % 3 == 0 and self.evt_ok:      # donanım buton bildirimi
                    self.cmd_q.put(("GET,EVT", "poll"))
            try:
                ser.reset_input_buffer()
                t0 = time.monotonic()
                ser.write((cmd + "\r\n").encode("ascii"))
                ser.flush()
                self.tx += 1
                raw = ser.readline()
                rtt = (time.monotonic() - t0) * 1000.0
            except Exception as exc:
                if not stop_evt.is_set():
                    self.ui_q.put(("DISCONNECT", "USB bağlantısı koptu."))
                break
            if not raw:
                self.err += 1
                streak += 1
                self.ui_q.put(("TIMEOUT", cmd))
                if streak >= self.MAX_TIMEOUTS:
                    self.ui_q.put(("DISCONNECT", "Cihaz yanıt vermiyor."))
                    break
                continue
            streak = 0
            self.rx += 1
            resp = raw.decode("ascii", errors="replace").strip()
            self.ui_q.put(("PACKET", dict(cmd=cmd, src=src, resp=resp, dt=datetime.now(),
                                          rtt=rtt, mono=time.monotonic())))

    # ------------------------------------------------------------ KOMUTLAR
    def _send(self, cmd, src="user"):
        if not self.connected:
            self._feedback("Önce cihaza bağlanın.", C_ERR)
            return False
        self.cmd_q.put((cmd, src))
        return True

    def _call_floor(self, f):
        self._send(f"CALL,{f}", "user")

    def _step_floor(self, d):
        f = self.cur["floor"] + d
        if f < 0 or f > 3:
            self._feedback("Kabin zaten en " + ("üst" if d > 0 else "alt") + " katta.", C_WARN)
            return
        self._send(f"CALL,{f}", "user")

    def _do_stop(self):
        if self._send("STOP", "user"):
            self.last_stop_sent = time.monotonic()

    def _do_clr(self):
        if not self.connected:
            self._feedback("Önce cihaza bağlanın.", C_ERR)
            return
        ok = messagebox.askyesno(
            "Kilidi Kaldır",
            "Acil stop kilidi kaldırılacak.\n\n"
            "• Kabinde kimse olmadığından / kuyunun güvenli olduğundan emin misiniz?\n"
            "• Fiziksel E-STOP butonu serbest bırakılmış olmalıdır.\n\n"
            "Devam edilsin mi?", icon="warning")
        if ok:
            self._send("CLR", "user")

    def _feedback(self, msg, color):
        self.lbl_feedback.configure(text=msg, fg=color)

    # ------------------------------------------------------------ UI KUYRUĞU
    def _pump(self):
        try:
            while True:
                item = self.ui_q.get_nowait()
                kind = item[0]
                if kind == "PACKET":
                    self._on_packet(item[1])
                elif kind == "TIMEOUT":
                    self._on_timeout(item[1])
                elif kind == "DISCONNECT":
                    self._disconnect(item[1])
        except queue.Empty:
            pass
        self.root.after(30, self._pump)

    def _on_timeout(self, cmd):
        self.ui_to_streak += 1
        if self.ui_to_streak == 1:
            self.add_event("Bağlantı", "Cihazdan yanıt alınamıyor. Bağlantıyı kontrol edin.", "Uyarı")

    def _on_packet(self, p):
        if self.ser is None:
            return
        if self.ui_to_streak:
            self.add_event("Bağlantı", "Bağlantı düzeldi.", "Bilgi")
            self.ui_to_streak = 0
        resp, cmd = p["resp"], p["cmd"]
        parts = resp.split(",")
        if cmd == "GET,EVT":
            self._on_evt(parts, p)
            return
        if parts[0] == "STATUS" and len(parts) == 5:
            self._on_status(parts, p)
        elif parts[0] == "LOG" and len(parts) == 4:
            self._on_log(parts, p)
        else:
            self._on_cmd_result(cmd, resp, p)

    # ------------------------------------------------------------ DONANIM BUTON BİLDİRİMİ
    def _on_evt(self, parts, p):
        if parts[0] != "EVT" or len(parts) != 2:
            if self.evt_ok:
                self.evt_ok = False
                self.add_event("Sistem", "Donanım butonu uyarıları kullanılamıyor (cihaz yazılımı güncel değil).", "Uyarı")
            return
        try:
            n = int(parts[1])
        except ValueError:
            return
        if not self.evt_seen:
            self.evt_seen = True
            self.add_event("Sistem", "Donanım butonları izleniyor.", "Bilgi")
        up, dn = bool(n & 0x01), bool(n & 0x02)
        if not (up or dn):
            return
        name = "UP" if up and not dn else ("DOWN" if dn and not up else "UP + DOWN")
        f = self.cur["floor"]
        lvl, col = "Uyarı", C_ERR
        if n & 0x04:
            msg = (f"Donanım {name} butonuna basıldı: REDDEDİLDİ, sistem kilitli "
                   f"(acil stop veya sensör arızası).")
        elif n & 0x08:
            msg = f"Donanım {name} butonuna basıldı: REDDEDİLDİ, kabinde aşırı yük var."
        elif n & 0x10:
            side = "üst" if up and not dn else ("alt" if dn and not up else "uç")
            msg = f"Donanım {name} butonuna basıldı: kabin zaten en {side} katta, çağrı yok sayıldı."
            col = C_WARN
        else:
            lvl, col = "Bilgi", C_OK
            if up != dn:
                tgt = f + 1 if up else f - 1
                if 0 <= tgt <= 3:
                    if tgt not in self.gui_targets:
                        self.gui_targets.append(tgt)
                    self._refresh_floor_buttons()
                    self._draw_shaft()
                msg = f"Donanım {name} butonuna basıldı: {tgt}. kata çağrı alındı."
            else:
                msg = "Donanım UP ve DOWN butonlarına birlikte basıldı."
        self._feedback(msg, col)
        self.add_event("Donanım", msg, lvl, f"GET,EVT → {p['resp']}")

    # ------------------------------------------------------------ STATUS
    def _on_status(self, parts, p):
        try:
            floor, load, vref, state = int(parts[1]), int(parts[2]), float(parts[3]), parts[4].strip()
        except ValueError:
            self.err += 1
            return
        prev = dict(self.cur) if self.cur_valid else None
        new = dict(floor=floor, load=load, vref=vref, state=state)
        prev_cls = self.load_cls.cls
        if state not in FAULTS:
            self.load_cls.update(load)
        self.last_rx, self.last_rtt = p["mono"], p["rtt"]

        self._update_direction(prev, new)
        self.cur, self.cur_valid = new, True
        self._log_transitions(prev, new, prev_cls, self.load_cls.cls)

        if state in ("DOOR", "IDLE"):
            self.gui_targets = [t for t in self.gui_targets if t != floor]
        if state in LOCKISH:
            self.gui_targets.clear()

        t = p["mono"] - self.session_t0
        cls_lbl = "ARIZA" if state in FAULTS else CLASS_LABEL[self.load_cls.cls]
        last = self.telemetry[-1] if self.telemetry else None
        if (last is None or t - last[1] >= 0.25 or last[2] != floor
                or last[6] != state or last[4] != cls_lbl):
            self.telemetry.append((p["dt"], t, floor, load, cls_lbl, vref, state, p["rtt"]))
        self.h_t.append(t)
        self.h_load.append(load)
        self.h_vref.append(vref)
        self.plot_dirty = True
        self._refresh_all()

    def _guess_dir(self, floor):
        if floor <= 0:
            return 1
        if floor >= 3:
            return -1
        above = any(t > floor for t in self.gui_targets)
        below = any(t < floor for t in self.gui_targets)
        if self.last_trip_dir >= 0:
            return 1 if above else (-1 if below else 0)
        return -1 if below else (1 if above else 0)

    def _update_direction(self, prev, new):
        s, f = new["state"], new["floor"]
        ps = prev["state"] if prev else None
        if s == "MOVING":
            if ps != "MOVING" and ps != "OVERLOAD":
                self.trip_dir, self.progress = 0, 0.0
            elif ps == "MOVING" and f != prev["floor"]:
                self.trip_dir = 1 if f > prev["floor"] else -1
                self.last_trip_dir = self.trip_dir
                self.progress = 0.0
            self.dir = self.trip_dir if self.trip_dir else self._guess_dir(f)
        elif s in ("IDLE", "DOOR"):
            self.dir, self.trip_dir, self.progress = 0, 0, 0.0
        elif s in LOCKISH:
            self.dir, self.trip_dir, self.progress = 0, 0, 0.0
        # OVERLOAD: yön ve ilerleme aynen donar

    # ------------------------------------------------------------ OLAY ÜRETİMİ
    def _dir_txt(self, d):
        return "yukarı" if d > 0 else ("aşağı" if d < 0 else "yön belirleniyor")

    def _log_transitions(self, prev, new, pcls, ncls):
        f, s, ld = new["floor"], new["state"], new["load"]
        if prev is None:
            self.add_event("Sistem", f"Bağlantı kuruldu: kabin {f}. katta, {self._state_tr(s).lower()}, yük {ld} kg.", "Bilgi")
            if s in LOCKISH or s == "OVERLOAD":
                self.add_event("Alarm", f"Bağlandığında sistem zaten {self._state_tr(s).lower()} durumundaydı.", "Alarm")
            return
        ps = prev["state"]
        if s != ps:
            if s in FAULTS:
                why = ("bağlantı kopuk" if s == "FAULT_OPEN"
                       else "kısa devre")
                self.add_event("Arıza", f"YÜK SENSÖRÜ ARIZASI: {why}. Güvenlik kilidi devrede.", "Alarm")
            elif ps in FAULTS and s == "LOCKED":
                self.add_event("Arıza", "Sensör arızası giderildi; ancak acil stop kilidi hâlâ aktif (Kilidi Kaldır gerekli).", "Uyarı")
            elif ps in FAULTS:
                self.add_event("Arıza", "Sensör arızası giderildi, kilit kalktı.", "Bilgi")
            elif s == "LOCKED":
                if time.monotonic() - self.last_stop_sent < 3.0:
                    self.add_event("Alarm", f"ACİL STOP: panelden acil stop uygulandı. Kabin {f}. katta donduruldu.", "Alarm")
                else:
                    self.add_event("Alarm", f"ACİL STOP: acil stop butonuna basıldı. Kabin {f}. katta donduruldu.", "Alarm")
                self._auto_log()
            elif ps in LOCKISH:
                self.add_event("Alarm", f"Kilit kaldırıldı. Kabin {f}. katta.", "Bilgi")
            elif s == "OVERLOAD":
                self.add_event("Alarm", f"AŞIRI YÜK: {ld} kg (sınır {OVER_KG} kg). Hareket kilitlendi.", "Alarm")
                self._auto_log()
            elif ps == "OVERLOAD":
                self.add_event("Durum", f"Aşırı yük kalktı ({ld} kg). Normal çalışmaya dönüldü.", "Bilgi")
            elif s == "MOVING":
                pre = "Kapı kapandı. " if ps == "DOOR" else ""
                self.add_event("Hareket", f"{pre}Kabin {f}. kattan hareket etti ({self._dir_txt(self.dir)}).", "Bilgi")
            elif s == "DOOR":
                if ps == "MOVING":
                    self.add_event("Hareket", f"Kabin {f}. kata vardı, kapı açıldı.", "Bilgi")
                else:
                    self.add_event("Kapı", f"{f}. katta kapı açıldı.", "Bilgi")
                self._auto_log()
            elif s == "IDLE":
                if ps == "DOOR":
                    self.add_event("Kapı", f"Kapı kapandı, kabin {f}. katta beklemede.", "Bilgi")
                else:
                    self.add_event("Hareket", f"Kabin {f}. katta durdu, beklemede.", "Bilgi")
            else:
                self.add_event("Durum", f"Durum değişti: {self._state_tr(ps).lower()} → {self._state_tr(s).lower()}.", "Uyarı")
        elif s == "MOVING" and f != prev["floor"]:
            self.add_event("Hareket", f"Kabin {f}. katı geçti ({self._dir_txt(self.dir)}).", "Bilgi")

        if ncls != pcls and not (ncls == "OVER" and s == "OVERLOAD") and not (pcls == "OVER" and ps == "OVERLOAD") \
                and s not in FAULTS and ps not in FAULTS:
            lvl = "Uyarı" if ncls != "LIGHT" else "Bilgi"
            tail = {"LIGHT": "Kabin normal hızda hareket edecek.",
                    "HEAVY": "Kabin daha yavaş hareket edecek.", "OVER": ""}[ncls]
            self.add_event("Yük", f"Yük sınıfı {CLASS_LABEL[pcls]} → {CLASS_LABEL[ncls]} ({ld} kg). {tail}".strip(), lvl)

    def _auto_log(self):
        now = time.monotonic()
        if now - self.last_auto_log < 1.0:
            return
        self.last_auto_log = now
        self.root.after(700, lambda: self.connected and self.cmd_q.put(("GET,LOG", "auto")))

    def add_event(self, cat, text, level="Bilgi", raw=""):
        now = datetime.now()
        t = (time.monotonic() - self.session_t0) if self.session_t0 and self.connected else None
        ctx = self.cur if self.cur_valid else None
        ev = dict(no=len(self.events) + 1, dt=now, t=t, cat=cat, level=level, text=text, raw=raw,
                  floor=ctx["floor"] if ctx else None, load=ctx["load"] if ctx else None,
                  vref=ctx["vref"] if ctx else None, state=ctx["state"] if ctx else None,
                  dir=self.dir if ctx else 0)
        self.events.append(ev)
        self.tree.insert("", tk.END, values=(now.strftime("%H:%M:%S"), cat, text), tags=(level,))
        kids = self.tree.get_children()
        if len(kids) > self.MAX_TREE_ROWS:
            self.tree.delete(*kids[:len(kids) - self.MAX_TREE_ROWS])
        self.tree.yview_moveto(1.0)
        self.lbl_evcount.configure(text=f"{len(self.events)} olay")

    # ------------------------------------------------------------ LOG / KOMUT YANITLARI
    def _on_log(self, parts, p):
        try:
            fl, tr, al = int(parts[1]), int(parts[2]), int(parts[3])
        except ValueError:
            self.err += 1
            return
        self.bb_floor.configure(text=str(fl))
        self.bb_trips.configure(text=str(tr))
        self.bb_alarms.configure(text=str(al))
        self.bb_time.configure(text=p["dt"].strftime("%H:%M:%S"))
        changed = self.bb_last != (fl, tr, al)
        self.bb_last = (fl, tr, al)
        src = p["src"]
        if src in ("user", "connect") or changed:
            who = {"user": "Kullanıcı", "connect": "Bağlantı anı", "auto": "Otomatik"}.get(src, src)
            self.bb_reads.append((p["dt"], fl, tr, al, who))
            self.add_event("Kara Kutu", f"Kara kutu okundu: son kat {fl}, toplam sefer {tr}, toplam alarm {al}.",
                           "Bilgi", raw=f"{p['cmd']} → {p['resp']}")
        if src == "user":
            self._feedback(f"Kara kutu okundu → son kat {fl}, sefer {tr}, alarm {al}", "#a5b4fc")

    def _on_cmd_result(self, cmd, resp, p):
        raw = f"{cmd} → {resp}"
        if cmd.startswith("CALL,") and len(cmd) == 6:
            f = int(cmd[5])
            if resp == "OK":
                if f not in self.gui_targets:
                    self.gui_targets.append(f)
                msg = f"{f}. kata çağrı KABUL EDİLDİ."
                self._feedback(msg, C_OK)
                self.add_event("Komut", msg, "Bilgi", raw)
            elif resp == "ERR,OVERLOAD":
                msg = f"{f}. kata çağrı REDDEDİLDİ: kabinde aşırı yük var."
                self._feedback(msg, C_ERR)
                self.add_event("Komut", msg, "Uyarı", raw)
            elif resp == "ERR,LOCKED":
                msg = f"{f}. kata çağrı REDDEDİLDİ: sistem kilitli (acil stop veya sensör arızası)."
                self._feedback(msg, C_ERR)
                self.add_event("Komut", msg, "Uyarı", raw)
            else:
                self._unknown(cmd, resp)
        elif cmd == "STOP":
            if resp == "OK":
                self._feedback("ACİL STOP uygulandı. Kabin kilitlendi.", C_WARN)
                self.add_event("Komut", "ACİL STOP uygulandı.", "Alarm", raw)
                self._auto_log()
            else:
                self._unknown(cmd, resp)
        elif cmd == "CLR":
            if resp == "OK":
                self._feedback("Kilit kaldırıldı. Sistem normal çalışmaya dönüyor.", C_OK)
                self.add_event("Komut", "Kilit kaldırıldı.", "Bilgi", raw)
                self._auto_log()
            elif resp == "ERR,LOCKED":
                msg = ("Kilit kaldırılamadı: acil stop butonu hâlâ basılı veya yük sensörü arızalı. "
                       "Önce bunu giderin.")
                self._feedback(msg, C_ERR)
                self.add_event("Komut", msg, "Uyarı", raw)
            else:
                self._unknown(cmd, resp)
        else:
            self._unknown(cmd, resp)

    def _unknown(self, cmd, resp):
        msg = "Cihazdan beklenmeyen bir yanıt alındı."
        self._feedback(msg, C_WARN)
        self.add_event("Komut", msg, "Uyarı", f"{cmd} → {resp}")

    # ------------------------------------------------------------ GÖRÜNÜM GÜNCELLEME
    def _banner_style(self):
        s, d = self.cur["state"], self.dir
        if s == "MOVING":
            if d > 0:
                return "▲  YUKARI ÇIKIYOR", LED_UP, "white"
            if d < 0:
                return "▼  AŞAĞI İNİYOR", LED_DOWN, "white"
            return "●  HAREKET HALİNDE", C_UNKNOWN_DIR, "white"
        table = {
            "IDLE": ("BEKLEMEDE", C_IDLE, "white"),
            "DOOR": ("KAPI AÇIK", LED_DOOR, "#1a1204"),
            "OVERLOAD": ("AŞIRI YÜK", LED_ALARM, "white"),
            "LOCKED": ("ACİL STOP KİLİDİ", LED_ALARM, "white"),
            "FAULT_OPEN": ("SENSÖR KABLOSU KOPUK", C_FAULT, "white"),
            "FAULT_SHORT": ("SENSÖR KISA DEVRE", C_FAULT, "white"),
            "OFFLINE": ("BAĞLANTI YOK", C_OFFLINE, "white"),
        }
        return table.get(s, (s, C_OFFLINE, "white"))

    def _leds(self):
        s, d = self.cur["state"], self.dir
        up = down = door = alarm = False
        if s == "MOVING":
            up, down = d > 0, d < 0
        elif s == "DOOR":
            door = True
        elif s == "OVERLOAD":
            door = alarm = True
        elif s in LOCKISH:
            alarm = True
        return up, down, door, alarm

    def _sentence(self):
        c = self.cur
        s, f, kg, d = c["state"], c["floor"], c["load"], self.dir
        if s == "OFFLINE":
            return "Bağlantı bekleniyor. Bir COM portu seçip \"Bağlan\" düğmesine basın."
        if s == "IDLE":
            return f"Kabin {f}. katta, beklemede. Kapı kapalı, hareket yok."
        if s == "MOVING":
            slow = " Ağır yük: yavaş seyir." if self.load_cls.cls == "HEAVY" else ""
            if d:
                return f"Kabin {'yukarı çıkıyor' if d > 0 else 'aşağı iniyor'}: {f}. kat → {f + d}. kat.{slow}"
            return f"Kabin {f}. kattan hareket etti, yön belirleniyor…{slow}"
        if s == "DOOR":
            return f"Kabin {f}. katta, kapı AÇIK. Birkaç saniye sonra kapanacak."
        if s == "OVERLOAD":
            return (f"Aşırı yük ({kg} kg)! Kabin {f}. katta kilitli. "
                    f"Yük {OVER_KG - HYST_KG} kg altına inene kadar hareket edemez.")
        if s == "LOCKED":
            return f'Acil stop kilidi aktif. Kabin {f}. katta donduruldu. Açmak için "Kilidi Kaldır" düğmesini kullanın.'
        if s == "FAULT_OPEN":
            return "Yük sensörü bağlantısı kopuk. Güvenlik kilidi devrede; arıza giderilmeden kilit kaldırılamaz."
        if s == "FAULT_SHORT":
            return "Yük sensöründe kısa devre var. Güvenlik kilidi devrede; arıza giderilmeden kilit kaldırılamaz."
        return s

    def _apply_banner(self):
        text, color, fg = self._banner_style()
        if self.cur["state"] in BLINK_STATES and self.blink:
            color = shade(color, 0.45)
        self.banner.configure(text=text, bg=color, fg=fg)

    def _draw_leds(self):
        c = self.led_canvas
        c.delete("all")
        w = max(c.winfo_width(), 200)
        names = (("UP", LED_UP), ("DOWN", LED_DOWN), ("DOOR", LED_DOOR), ("ALARM", LED_ALARM))
        for i, (on, (nm, col)) in enumerate(zip(self._leds(), names)):
            cx, cy, r = w * (i + 0.5) / 4, 24, 12
            if on:
                c.create_oval(cx - r - 6, cy - r - 6, cx + r + 6, cy + r + 6, fill=shade(col, 0.35), outline="")
                c.create_oval(cx - r, cy - r, cx + r, cy + r, fill=col, outline=shade(col, 1.3), width=2)
            else:
                c.create_oval(cx - r, cy - r, cx + r, cy + r, fill=shade(col, 0.22), outline=shade(col, 0.45), width=2)
            c.create_text(cx, 52, text=nm, fill=TEXT if on else MUTED, font=(FONT, 8, "bold"))

    def _cab_pos(self):
        f = self.cur["floor"]
        if self.cur["state"] in ("MOVING", "OVERLOAD") and self.dir:
            return f + self.dir * self.progress
        return float(f)

    def _draw_shaft(self):
        c = self.shaft
        c.delete("all")
        w, h = max(c.winfo_width(), 200), max(c.winfo_height(), 200)
        mx, my = 14, 12
        sw, sh = w - 2 * mx, h - 2 * my
        fh = sh / 4.0
        c.create_rectangle(mx, my, mx + sw, my + sh, outline=BORDER, width=2)
        for f in range(4):
            y0 = my + (3 - f) * fh
            if f > 0:
                c.create_line(mx, y0 + fh, mx + sw, y0 + fh, fill=BORDER, dash=(4, 3))
            c.create_text(mx + 10, y0 + fh / 2, text=f"KAT {f}", anchor="w", fill=MUTED, font=(FONT, 9, "bold"))
            if f in self.gui_targets:
                c.create_text(mx + sw - 8, y0 + 12, text="● çağrı", anchor="e", fill=LED_DOOR, font=(FONT, 8, "bold"))

        _, color, _ = self._banner_style()
        s = self.cur["state"]
        pos = self._cab_pos()
        cy = my + (3 - pos) * fh + fh / 2
        x1, x2 = mx + 70, mx + sw - 14
        y1, y2 = cy - fh / 2 + 7, cy + fh / 2 - 7
        c.create_rectangle(x1, y1, x2, y2, fill=mix(PLOT_BG, color, 0.28), outline=color, width=3)
        mid = (x1 + x2) / 2
        if s == "DOOR":
            c.create_rectangle(mid - 14, y1 + 4, mid + 14, y2 - 4, fill="#fde68a", outline="")
        else:
            c.create_line(mid, y1 + 4, mid, y2 - 4, fill=color, width=2)
        arrow = "▲" if (s == "MOVING" and self.dir > 0) else ("▼" if (s == "MOVING" and self.dir < 0) else "")
        label = f"{arrow} {self.cur['load']} kg".strip() if s != "OFFLINE" else "ÇEVRİMDIŞI"
        c.create_text((x1 + x2) / 2, y1 + 13, text=label, fill=TEXT, font=(FONT, 9, "bold"))

    def _refresh_floor_buttons(self):
        on = self.connected
        for f, b in enumerate(self.floor_btns):
            cur = on and self.cur["floor"] == f
            tgt = f in self.gui_targets
            b.configure(state=tk.NORMAL if on else tk.DISABLED,
                        bg="#1d4ed8" if cur else "#42557a",
                        highlightthickness=2 if tgt else 0, highlightbackground=LED_DOOR)
        for b in (self.btn_up1, self.btn_dn1, self.btn_stop, self.btn_clr):
            b.configure(state=tk.NORMAL if on else tk.DISABLED)

    def _refresh_all(self):
        c = self.cur
        self._apply_banner()
        self.lbl_sentence.configure(text=self._sentence())
        self._draw_leds()
        if self.cur_valid:
            dsp = "-" if c["state"] in LOCKISH else str(c["floor"])
            self.val_floor.configure(text=dsp)
            self.val_load.configure(text=f"{c['load']} kg")
            self.val_vref.configure(text=f"{c['vref']:.2f} V")
            if c["state"] in FAULTS:
                self.val_cls.configure(text="ARIZA", fg=C_ERR)
            else:
                k = self.load_cls.cls
                self.val_cls.configure(text=CLASS_LABEL[k], fg=CLASS_COLOR[k])
        else:
            self.val_floor.configure(text="-")
            self.val_load.configure(text="0 kg")
            self.val_vref.configure(text="0.00 V")
            self.val_cls.configure(text="-", fg=TEXT)
        self._refresh_floor_buttons()
        self._draw_shaft()

    def _update_plots(self):
        if not self.h_t:
            return
        t = list(self.h_t)
        self.line_l.set_data(t, list(self.h_load))
        self.line_r.set_data(t, list(self.h_vref))
        tmax = max(t[-1], self.WINDOW_S)
        for ax in (self.ax_l, self.ax_r):
            ax.set_xlim(tmax - self.WINDOW_S, tmax + 0.3)
        for attr in ("fill_l", "fill_r"):
            old = getattr(self, attr)
            if old is not None:
                old.remove()
        self.fill_l = self.ax_l.fill_between(t, list(self.h_load), color="#38bdf8", alpha=0.12)
        self.fill_r = self.ax_r.fill_between(t, list(self.h_vref), step="post", color="#a78bfa", alpha=0.15)
        self._set_plot_titles(self.h_load[-1], self.h_vref[-1])
        self.cv_l.draw_idle()
        self.cv_r.draw_idle()

    def _update_health(self):
        self.lbl_clock.configure(text=datetime.now().strftime("%d.%m.%Y  %H:%M:%S"))
        if not self.connected:
            self.hb_dot.itemconfigure(self.hb_item, fill=C_OFFLINE)
            self.lbl_hb_top.configure(text="BAĞLI DEĞİL", fg=MUTED)
            for l in (self.h_last, self.h_sess):
                l.configure(text="-", fg=TEXT)
            return
        age = (time.monotonic() - self.last_rx) if self.last_rx else None
        if age is None:
            col, txt = C_WARN, "BAĞLANIYOR…"
        elif age < 0.6:
            col, txt = C_OK, "BAĞLANTI İYİ"
        elif age < 1.5:
            col, txt = C_WARN, "BAĞLANTI ZAYIF"
        else:
            col, txt = C_ERR, "BAĞLANTI KOPUYOR"
        self.hb_dot.itemconfigure(self.hb_item, fill=col)
        self.lbl_hb_top.configure(text=txt, fg=col)
        short = {"BAĞLANTI İYİ": "İyi", "BAĞLANTI ZAYIF": "Zayıf",
                 "BAĞLANTI KOPUYOR": "Kopuyor", "BAĞLANIYOR…": "Bağlanıyor"}
        self.h_last.configure(text=short.get(txt, "-"), fg=col)
        el = int(time.monotonic() - self.session_t0)
        self.h_sess.configure(text=f"{el // 3600:02d}:{el % 3600 // 60:02d}:{el % 60:02d}")

    def _anim_loop(self):
        self._anim_n += 1
        redraw = False
        if self._anim_n % 10 == 0:
            self.blink = not self.blink
            self._apply_banner()
            self._draw_leds()
        if self.cur["state"] == "MOVING" and self.dir:
            spf = SEC_PER_FLOOR["HEAVY"] if self.load_cls.cls == "HEAVY" else SEC_PER_FLOOR["LIGHT"]
            np_ = min(0.97, self.progress + 0.05 / spf)
            if np_ != self.progress:
                self.progress = np_
                redraw = True
        if redraw:
            self._draw_shaft()
        if self._anim_n % 4 == 0:
            self._update_health()
        now = time.monotonic()
        if self.plot_dirty and now - self.last_plot > 0.2:
            self.plot_dirty = False
            self.last_plot = now
            self._update_plots()
        self.root.after(50, self._anim_loop)

    # ------------------------------------------------------------ GÜNLÜK / EXCEL
    def _clear_log(self):
        if not self.events:
            return
        if messagebox.askyesno("Günlüğü temizle",
                               "Ekrandaki ve bellekteki tüm olay kayıtları silinecek.\n"
                               "(Önce Excel'e aktarmak isteyebilirsiniz.)\n\nDevam edilsin mi?", icon="warning"):
            self.events.clear()
            self.tree.delete(*self.tree.get_children())
            self.lbl_evcount.configure(text="0 olay")

    def _export_excel(self):
        if not OPENPYXL_OK:
            messagebox.showerror("Kütüphane eksik", "Excel çıktısı için openpyxl gerekli.\n\nKurulum:  pip install openpyxl")
            return
        if not self.events:
            messagebox.showinfo("Kayıt yok", "Henüz aktarılacak bir olay kaydı yok.")
            return
        default = datetime.now().strftime("asansor_kayit_%Y%m%d_%H%M%S.xlsx")
        path = filedialog.asksaveasfilename(
            title="Kaydı Excel olarak kaydet", defaultextension=".xlsx", initialfile=default,
            filetypes=[("Excel Çalışma Kitabı (*.xlsx)", "*.xlsx")])
        if not path:
            return
        if not path.lower().endswith(".xlsx"):
            path += ".xlsx"
        try:
            self._write_workbook(path)
        except PermissionError:
            messagebox.showerror("Dosya yazılamadı", "Dosya başka bir programda (örn. Excel) açık olabilir.\n"
                                 "Kapatıp tekrar deneyin veya farklı bir ad seçin.")
            return
        except Exception as exc:
            messagebox.showerror("Dışa aktarma hatası", f"Dosya oluşturulamadı:\n{exc}")
            return
        self.add_event("Sistem", f"Kayıt Excel dosyasına aktarıldı: {path}", "Bilgi")
        messagebox.showinfo("Kaydedildi", f"Kayıt başarıyla kaydedildi:\n{path}")

    def _state_tr(self, st, d=0):
        if st == "MOVING":
            return {1: "Hareket (yukarı)", -1: "Hareket (aşağı)"}.get(d, "Hareket")
        return "-" if st is None else STATE_TR.get(st, st)

    def _write_workbook(self, path):
        hdr_font = Font(bold=True, color="FFFFFF", size=11)
        hdr_fill = PatternFill("solid", fgColor="1F2A44")
        thin = Side(style="thin", color="D0D7E2")
        border = Border(left=thin, right=thin, top=thin, bottom=thin)
        lvl_fill = {"Alarm": PatternFill("solid", fgColor="FDE2E2"),
                    "Uyarı": PatternFill("solid", fgColor="FEF3C7")}

        def sheet(ws, headers, widths):
            ws.append(headers)
            for i, w in enumerate(widths, 1):
                ws.column_dimensions[get_column_letter(i)].width = w
                c = ws.cell(row=1, column=i)
                c.font, c.fill, c.border = hdr_font, hdr_fill, border
                c.alignment = Alignment(horizontal="center", vertical="center")
            ws.row_dimensions[1].height = 26
            ws.freeze_panes = "A2"

        wb = Workbook()

        # 1) OLAY GÜNLÜĞÜ (ana sayfa, sade)
        ws = wb.active
        ws.title = "Olay Günlüğü"
        sheet(ws, ["Tarih", "Saat", "Durum", "Olay", "Kat", "Yük (kg)"], [12, 10, 28, 100, 7, 10])
        for e in self.events:
            ws.append([e["dt"].date(), e["dt"].time().replace(microsecond=0),
                       self._state_tr(e["state"], e.get("dir", 0)), e["text"], e["floor"], e["load"]])
            r = ws.max_row
            ws.cell(r, 1).number_format = "DD.MM.YYYY"
            ws.cell(r, 2).number_format = "HH:MM:SS"
            fill = lvl_fill.get(e["level"])
            for col in range(1, 7):
                c = ws.cell(r, col)
                c.border = border
                c.alignment = Alignment(vertical="center", wrap_text=(col == 4),
                                        horizontal="left" if col in (3, 4) else "center")
                if fill:
                    c.fill = fill
        ws.auto_filter.ref = f"A1:F{ws.max_row}"

        # 2) TELEMETRİ (ölçüm verileri ayrı sayfada, grafiklerle)
        wt = wb.create_sheet("Telemetri")
        sheet(wt, ["Tarih", "Saat", "Süre (s)", "Kat", "Yük (kg)", "Yük Sınıfı", "Hız Ref. (V)", "Durum"],
              [12, 10, 10, 6, 10, 12, 13, 20])
        for dt, t, fl, ld, cl, vr, st, _rtt in self.telemetry:
            wt.append([dt.date(), dt.time().replace(microsecond=0), round(t, 2), fl, ld, cl, vr,
                       STATE_TR.get(st, "Hareket" if st == "MOVING" else st)])
            r = wt.max_row
            wt.cell(r, 1).number_format = "DD.MM.YYYY"
            wt.cell(r, 2).number_format = "HH:MM:SS"
            wt.cell(r, 7).number_format = "0.00"
        n = len(self.telemetry)
        if n > 1:
            for ycol, title, ytitle, anchor in ((5, "Kabin Yükü", "kg", "J2"), (7, "Hız Referansı", "V", "J20")):
                ch = ScatterChart()
                ch.title, ch.style, ch.height, ch.width = title, 13, 8.5, 20
                ch.x_axis.title, ch.y_axis.title = "Süre (s)", ytitle
                ch.x_axis.delete = False
                ch.y_axis.delete = False
                xs = Reference(wt, min_col=3, min_row=2, max_row=n + 1)
                ys = Reference(wt, min_col=ycol, min_row=1, max_row=n + 1)
                sr = Series(ys, xs, title_from_data=True)
                sr.marker.symbol = "none"
                sr.smooth = False
                ch.series.append(sr)
                wt.add_chart(ch, anchor)

        # 3) KARA KUTU
        wk = wb.create_sheet("Kara Kutu")
        sheet(wk, ["Tarih", "Saat", "Son Kat", "Toplam Sefer", "Toplam Alarm", "Okuma"], [12, 10, 10, 14, 14, 16])
        for dt, fl, tr, al, who in self.bb_reads:
            wk.append([dt.date(), dt.time().replace(microsecond=0), fl, tr, al, who])
            wk.cell(wk.max_row, 1).number_format = "DD.MM.YYYY"
            wk.cell(wk.max_row, 2).number_format = "HH:MM:SS"

        # 4) ÖZET (kısa, en sonda)
        wo = wb.create_sheet("Özet")
        loads = [x[3] for x in self.telemetry]
        sec = int((datetime.now() - self.session_start).total_seconds()) if self.session_start else 0
        rows = [
            ("Rapor zamanı", datetime.now().strftime("%d.%m.%Y %H:%M:%S")),
            ("Port", self.port_name or "-"),
            ("Oturum süresi", f"{sec // 3600:02d}:{sec % 3600 // 60:02d}:{sec % 60:02d}"),
            ("Toplam olay", len(self.events)),
            ("Alarm olayı", sum(1 for e in self.events if e["level"] == "Alarm")),
            ("Uyarı olayı", sum(1 for e in self.events if e["level"] == "Uyarı")),
            ("Komut sayısı", sum(1 for e in self.events if e["cat"] == "Komut")),
            ("Maksimum yük (kg)", max(loads) if loads else "-"),
            ("Zaman aşımı / hata", self.err),
        ]
        wo.column_dimensions["A"].width = 24
        wo.column_dimensions["B"].width = 24
        for i, (k, v) in enumerate(rows, 1):
            wo.cell(i, 1, k).font = Font(bold=True)
            wo.cell(i, 2, v).alignment = Alignment(horizontal="left")
            wo.cell(i, 1).border = wo.cell(i, 2).border = border

        wb.save(path)

    # ------------------------------------------------------------ KAPANIŞ
    def _on_close(self):
        if self.connected:
            self._disconnect("Kullanıcı bağlantıyı kesti (pencere kapatıldı).")
        self.root.destroy()


if __name__ == "__main__":
    if not OPENPYXL_OK:
        print("UYARI: 'openpyxl' bulunamadı; Excel dışa aktarma çalışmaz. Kurulum: pip install openpyxl")
    tk_root = tk.Tk()
    ServicePanel(tk_root)
    tk_root.mainloop()