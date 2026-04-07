import json
import shlex
import socket
import stat
import struct
import threading
import time
import tkinter as tk
import re
from datetime import datetime
from pathlib import Path
from tkinter import messagebox, simpledialog, ttk

import paramiko


SERVER_PORT = 8889
SERVER_IP = "0.0.0.0"
HISTORY_FILE = Path(__file__).with_name("param_history.json")
COMMAND_HISTORY_FILE = Path(__file__).with_name("command_history.json")
MAX_COMMAND_HISTORY = 15
ANSI_ESCAPE_RE = re.compile(r"\x1b\[[0-?]*[ -/]*[@-~]")

client_socket = None
client_address = None
is_connected = False


def fmt_float(value):
    text = f"{value:.4f}".rstrip("0").rstrip(".")
    return text if text else "0"


def get_local_ip(preferred_host="10.20.235.97"):
    for host in (preferred_host, "8.8.8.8"):
        try:
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            sock.connect((host, 80))
            ip = sock.getsockname()[0]
            sock.close()
            if ip and not ip.startswith("127."):
                return ip
        except OSError:
            pass
    try:
        return socket.gethostbyname(socket.gethostname())
    except OSError:
        return "Unknown"


def load_history():
    if not HISTORY_FILE.exists():
        return {}
    try:
        return json.loads(HISTORY_FILE.read_text(encoding="utf-8"))
    except Exception:
        return {}


def save_history(history):
    HISTORY_FILE.write_text(json.dumps(history, ensure_ascii=False, indent=2), encoding="utf-8")


def load_command_history():
    if not COMMAND_HISTORY_FILE.exists():
        return []
    try:
        data = json.loads(COMMAND_HISTORY_FILE.read_text(encoding="utf-8"))
        if isinstance(data, list):
            return [str(item) for item in data if str(item).strip()][:MAX_COMMAND_HISTORY]
    except Exception:
        pass
    return []


def save_command_history(commands):
    trimmed = [str(item) for item in commands if str(item).strip()]
    COMMAND_HISTORY_FILE.write_text(
        json.dumps(trimmed[:MAX_COMMAND_HISTORY], ensure_ascii=False, indent=2),
        encoding="utf-8",
    )


def prune_temporary_history():
    history = load_history()
    changed = False
    cleaned = {}
    for date_key, entries in history.items():
        kept = [entry for entry in entries if entry.get("permanent", True)]
        if len(kept) != len(entries):
            changed = True
        if kept:
            cleaned[date_key] = kept
    if changed:
        save_history(cleaned)
    return cleaned if changed else history


def add_history(values, param_configs, permanent=False):
    history = load_history()
    now = datetime.now()
    date_key = now.strftime("%Y-%m-%d")
    entry = {
        "time": now.strftime("%H:%M:%S"),
        "note": "",
        "permanent": permanent,
        "param_configs": param_configs,
        **values,
    }
    history.setdefault(date_key, []).insert(0, entry)
    save_history(history)
    return entry


def update_history_entry(date_key, index, entry):
    history = load_history()
    if date_key in history and 0 <= index < len(history[date_key]):
        history[date_key][index] = entry
        save_history(history)


def history_text(entry):
    lines = [
        f"Time: {entry['time']}",
        f"Note: {entry.get('note', '') or 'None'}",
        f"Saved: {'Permanent' if entry.get('permanent', True) else 'Temporary'}",
        f"target_speed: {entry['target_speed']}",
        f"p_l: {fmt_float(entry['p_l'])}",
        f"i_l: {fmt_float(entry['i_l'])}",
        f"d_l: {fmt_float(entry['d_l'])}",
        f"p_r: {fmt_float(entry['p_r'])}",
        f"i_r: {fmt_float(entry['i_r'])}",
        f"d_r: {fmt_float(entry['d_r'])}",
        f"camera_kp: {fmt_float(entry['camera_kp'])}",
    ]
    param_configs = entry.get("param_configs", {})
    if param_configs:
        lines.append("")
        lines.append("Configs:")
        for name, config in param_configs.items():
            lines.append(
                f"{name}: step={config['step']}, min={config['min_val']}, max={config['max_val']}"
            )
    return "\n".join(lines)


def tcp_worker(sock, addr):
    global client_socket, client_address, is_connected
    client_socket = sock
    client_address = addr
    is_connected = True
    try:
        while sock.recv(1):
            pass
    except OSError:
        pass
    finally:
        try:
            sock.close()
        except OSError:
            pass
        if client_socket is sock:
            client_socket = None
            client_address = None
            is_connected = False


def start_tcp_server():
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        server.bind((SERVER_IP, SERVER_PORT))
        server.listen(1)
    except OSError:
        return
    while True:
        sock, addr = server.accept()
        if is_connected and client_socket is not None:
            sock.close()
            continue
        threading.Thread(target=tcp_worker, args=(sock, addr), daemon=True).start()


def send_pid_packet(values):
    global client_socket, client_address, is_connected
    if not is_connected or client_socket is None:
        return False
    payload = struct.pack(
        "!ifffffff",
        int(values["target_speed"]),
        float(values["p_l"]),
        float(values["i_l"]),
        float(values["d_l"]),
        float(values["p_r"]),
        float(values["i_r"]),
        float(values["d_r"]),
        float(values["camera_kp"]),
    )
    try:
        client_socket.sendall(struct.pack("!I", len(payload)))
        client_socket.sendall(payload)
        return True
    except OSError:
        try:
            client_socket.close()
        except OSError:
            pass
        client_socket = None
        client_address = None
        is_connected = False
        return False


class ParamRow(ttk.Frame):
    def __init__(self, master, name, var, config, cast_type):
        super().__init__(master, style="Card.TFrame", padding=(8, 6))
        self.var = var
        self.config_data = config
        self.cast_type = cast_type
        self.syncing = False

        ttk.Label(self, text=name, style="Name.TLabel", width=11, anchor="w").grid(row=0, column=0, padx=(0, 6), sticky="w")
        ttk.Button(self, text="-", style="Mini.TButton", width=2, command=self.on_minus).grid(row=0, column=1, padx=(0, 4))
        self.entry = ttk.Entry(self, style="Value.TEntry", width=10, justify="center")
        self.entry.grid(row=0, column=2, padx=(0, 4), sticky="ew")
        self.entry.bind("<Return>", self.on_commit)
        self.entry.bind("<FocusOut>", self.on_commit)
        ttk.Button(self, text="+", style="Mini.TButton", width=2, command=self.on_plus).grid(row=0, column=3, padx=(0, 4))
        ttk.Button(self, text="⚙", style="Gear.TButton", width=2, command=self.open_config).grid(row=0, column=4)
        self.scale = tk.Scale(self, from_=config["min_val"], to=config["max_val"], orient="horizontal", resolution=1 if cast_type is int else 0.1, variable=self.var, bg="#1f1f1f", fg="#ffffff", troughcolor="#5d3d0f", activebackground="#f6a21a", highlightthickness=0, bd=0, length=300, sliderlength=12, width=8, showvalue=0)
        self.scale.grid(row=1, column=0, columnspan=5, sticky="ew", pady=(4, 0))
        self.columnconfigure(2, weight=1)
        self.var.trace_add("write", self.sync_entry)
        self.sync_entry()

    def refresh_config(self, clamp_value=False):
        self.scale.configure(
            from_=self.config_data["min_val"],
            to=self.config_data["max_val"],
            resolution=1 if self.cast_type is int else 0.1,
        )
        if clamp_value:
            self.var.set(self.clamp(self.var.get()))
        self.sync_entry()

    def clamp(self, value):
        value = max(self.config_data["min_val"], min(self.config_data["max_val"], value))
        return int(round(value)) if self.cast_type is int else round(float(value), 4)

    def sync_entry(self, *_args):
        if self.syncing:
            return
        self.syncing = True
        self.entry.delete(0, tk.END)
        value = self.var.get()
        self.entry.insert(0, str(int(value)) if self.cast_type is int else fmt_float(float(value)))
        self.syncing = False

    def on_minus(self):
        self.var.set(self.clamp(self.var.get() - self.config_data["step"]))

    def on_plus(self):
        self.var.set(self.clamp(self.var.get() + self.config_data["step"]))

    def on_commit(self, _event=None):
        text = self.entry.get().strip()
        if not text:
            value = self.config_data["min_val"]
        else:
            try:
                value = self.cast_type(text)
            except ValueError:
                self.sync_entry()
                return
        if value < self.config_data["min_val"] or value > self.config_data["max_val"]:
            self.sync_entry()
            return
        self.var.set(self.clamp(value))

    def open_config(self):
        win = tk.Toplevel(self)
        win.title("Config")
        win.geometry("260x170")
        win.resizable(False, False)
        win.configure(bg="#171717")
        win.transient(self.winfo_toplevel())
        ttk.Label(win, text="Step", style="Dialog.TLabel").grid(row=0, column=0, padx=12, pady=10, sticky="e")
        ttk.Label(win, text="Min", style="Dialog.TLabel").grid(row=1, column=0, padx=12, pady=10, sticky="e")
        ttk.Label(win, text="Max", style="Dialog.TLabel").grid(row=2, column=0, padx=12, pady=10, sticky="e")
        step_entry = ttk.Entry(win, style="Dialog.TEntry", width=12)
        min_entry = ttk.Entry(win, style="Dialog.TEntry", width=12)
        max_entry = ttk.Entry(win, style="Dialog.TEntry", width=12)
        step_entry.grid(row=0, column=1, padx=12, pady=10)
        min_entry.grid(row=1, column=1, padx=12, pady=10)
        max_entry.grid(row=2, column=1, padx=12, pady=10)
        step_entry.insert(0, str(self.config_data["step"]))
        min_entry.insert(0, str(self.config_data["min_val"]))
        max_entry.insert(0, str(self.config_data["max_val"]))

        def save():
            try:
                parser = int if self.cast_type is int else float
                step = parser(step_entry.get())
                min_val = parser(min_entry.get())
                max_val = parser(max_entry.get())
                if step <= 0:
                    raise ValueError
                if min_val >= max_val:
                    raise ValueError
            except ValueError:
                return
            self.config_data["step"] = step
            self.config_data["min_val"] = min_val
            self.config_data["max_val"] = max_val
            self.refresh_config(clamp_value=False)
            win.destroy()

        ttk.Button(win, text="OK", style="Send.TButton", command=save).grid(row=3, column=0, padx=12, pady=12)
        ttk.Button(win, text="Cancel", style="Gear.TButton", command=win.destroy).grid(row=3, column=1, padx=12, pady=12)


class App:
    def __init__(self):
        prune_temporary_history()
        self.root = tk.Tk()
        self.root.geometry("1280x780")
        self.root.minsize(1180, 720)
        self.root.configure(bg="#161616")
        self.root.overrideredirect(True)
        self.ssh_client = None
        self.sftp_client = None
        self.shell_channel = None
        self.remote_cwd = ""
        self.remote_items = []
        self.command_history = load_command_history()
        self.history_index = None
        self.terminal_input_start = "1.0"
        self._build_style()
        self._build_state()
        self._build_ui()
        threading.Thread(target=start_tcp_server, daemon=True).start()
        self._update_status()

    def _build_style(self):
        style = ttk.Style(self.root)
        style.theme_use("clam")
        style.configure("Root.TFrame", background="#161616")
        style.configure("Panel.TFrame", background="#1b1b1b")
        style.configure("Card.TFrame", background="#1f1f1f")
        style.configure("DarkBar.TFrame", background="#101010")
        style.configure("BarTitle.TLabel", background="#101010", foreground="#f6ead0", font=("Segoe UI", 10, "bold"))
        style.configure("Section.TLabel", background="#161616", foreground="#fff3d6", font=("Segoe UI", 12, "bold"))
        style.configure("Name.TLabel", background="#1f1f1f", foreground="#f7efd8", font=("Segoe UI", 9, "bold"))
        style.configure("Hint.TLabel", background="#161616", foreground="#bba98b", font=("Segoe UI", 8))
        style.configure("Plain.TLabel", background="#161616", foreground="#f2ece1", font=("Segoe UI", 9))
        style.configure("Status.TFrame", background="#1b1b1b")
        style.configure("StatusHead.TLabel", background="#1b1b1b", foreground="#e8d4aa", font=("Segoe UI", 8, "bold"))
        style.configure("StatusText.TLabel", background="#1b1b1b", foreground="#f2ece1", font=("Segoe UI", 9))
        style.configure("Value.TEntry", fieldbackground="#2a2a2a", background="#2a2a2a", foreground="#fff7ea", insertcolor="#fff7ea", bordercolor="#2a2a2a", lightcolor="#2a2a2a", darkcolor="#2a2a2a", font=("Segoe UI", 9, "bold"))
        style.configure("Dialog.TLabel", background="#171717", foreground="#f3ead8", font=("Segoe UI", 9))
        style.configure("Dialog.TEntry", fieldbackground="#2a2a2a", background="#2a2a2a", foreground="#fff7ea", insertcolor="#fff7ea", font=("Segoe UI", 9))
        style.configure("Mini.TButton", background="#f6a21a", foreground="#1a1408", font=("Segoe UI", 9, "bold"), padding=(4, 1))
        style.configure("Send.TButton", background="#f6a21a", foreground="#1a1408", font=("Segoe UI", 10, "bold"), padding=(8, 6))
        style.configure("Gear.TButton", background="#303030", foreground="#ead9b6", font=("Segoe UI", 8, "bold"), padding=(6, 4))

    def _build_state(self):
        self.target_speed_var = tk.IntVar(value=0)
        self.p_l_var = tk.DoubleVar(value=0.0)
        self.i_l_var = tk.DoubleVar(value=0.0)
        self.d_l_var = tk.DoubleVar(value=0.0)
        self.p_r_var = tk.DoubleVar(value=0.0)
        self.i_r_var = tk.DoubleVar(value=0.0)
        self.d_r_var = tk.DoubleVar(value=0.0)
        self.camera_kp_var = tk.DoubleVar(value=0.0)
        self.ssh_host_var = tk.StringVar(value="10.20.235.97")
        self.ssh_port_var = tk.StringVar(value="22")
        self.ssh_user_var = tk.StringVar(value="root")
        self.ssh_password_var = tk.StringVar(value="")
        self.ssh_status_var = tk.StringVar(value="Disconnected")
        self.local_ip_var = tk.StringVar(value="本机地址: 获取中...")
        self.tcp_status_var = tk.StringVar(value="Waiting for TCP client...")
        self.remote_path_var = tk.StringVar(value="Not connected")
        self.param_configs = {
            "target_speed": {"step": 1, "min_val": 0, "max_val": 1000},
            "p_l": {"step": 0.1, "min_val": 0.0, "max_val": 1000.0},
            "i_l": {"step": 0.1, "min_val": 0.0, "max_val": 1000.0},
            "d_l": {"step": 0.1, "min_val": 0.0, "max_val": 1000.0},
            "p_r": {"step": 0.1, "min_val": 0.0, "max_val": 1000.0},
            "i_r": {"step": 0.1, "min_val": 0.0, "max_val": 1000.0},
            "d_r": {"step": 0.1, "min_val": 0.0, "max_val": 1000.0},
            "camera_kp": {"step": 0.1, "min_val": 0.0, "max_val": 1000.0},
        }

    def _build_ui(self):
        container = ttk.Frame(self.root, style="Root.TFrame", padding=12)
        container.pack(fill="both", expand=True)
        container.columnconfigure(0, weight=1)
        container.rowconfigure(1, weight=1)

        title = ttk.Frame(container, style="DarkBar.TFrame", padding=(10, 6))
        title.grid(row=0, column=0, sticky="ew", pady=(0, 10))
        title.columnconfigure(0, weight=1)
        ttk.Label(title, text="哦啊啊耶助手", style="BarTitle.TLabel").grid(row=0, column=0, sticky="w")
        self._bind_drag(title)
        tk.Button(title, text="历史", bg="#232323", fg="#f0e2c2", activebackground="#333333", activeforeground="#ffffff", bd=0, relief="flat", padx=8, command=self.open_history_window).grid(row=0, column=1, padx=(0, 4))
        tk.Button(title, text="-", bg="#232323", fg="#f0e2c2", activebackground="#333333", activeforeground="#ffffff", bd=0, relief="flat", width=3, command=self.root.iconify).grid(row=0, column=2, padx=(0, 4))
        tk.Button(title, text="X", bg="#232323", fg="#f0e2c2", activebackground="#8b2d2d", activeforeground="#ffffff", bd=0, relief="flat", width=3, command=self._shutdown).grid(row=0, column=3)

        content = ttk.Frame(container, style="Root.TFrame")
        content.grid(row=1, column=0, sticky="nsew")
        content.columnconfigure(0, weight=5)
        content.columnconfigure(1, weight=4)
        content.rowconfigure(0, weight=1)
        self._build_ssh_panel(content)
        self._build_param_panel(content)

    def _build_ssh_panel(self, parent):
        left = ttk.Frame(parent, style="Panel.TFrame", padding=10)
        left.grid(row=0, column=0, sticky="nsew", padx=(0, 8))
        left.columnconfigure(0, weight=1)
        left.rowconfigure(3, weight=1)
        ttk.Label(left, text="SSH", style="Section.TLabel").grid(row=0, column=0, sticky="w", pady=(0, 8))

        conn = ttk.Frame(left, style="Panel.TFrame")
        conn.grid(row=1, column=0, sticky="ew")
        for idx in range(4):
            conn.columnconfigure(idx, weight=1)
        ttk.Label(conn, text="地址", style="Plain.TLabel").grid(row=0, column=0, sticky="w")
        ttk.Label(conn, text="端口", style="Plain.TLabel").grid(row=0, column=1, sticky="w")
        ttk.Label(conn, text="用户", style="Plain.TLabel").grid(row=0, column=2, sticky="w")
        ttk.Label(conn, text="密码", style="Plain.TLabel").grid(row=0, column=3, sticky="w")
        ttk.Entry(conn, textvariable=self.ssh_host_var, style="Value.TEntry").grid(row=1, column=0, sticky="ew", padx=(0, 6))
        ttk.Entry(conn, textvariable=self.ssh_port_var, style="Value.TEntry").grid(row=1, column=1, sticky="ew", padx=(0, 6))
        ttk.Entry(conn, textvariable=self.ssh_user_var, style="Value.TEntry").grid(row=1, column=2, sticky="ew", padx=(0, 6))
        ttk.Entry(conn, textvariable=self.ssh_password_var, style="Value.TEntry", show="*").grid(row=1, column=3, sticky="ew")
        ttk.Label(conn, textvariable=self.local_ip_var, style="Hint.TLabel").grid(row=2, column=0, columnspan=4, sticky="w", pady=(6, 0))

        bar = ttk.Frame(left, style="Panel.TFrame")
        bar.grid(row=2, column=0, sticky="ew", pady=(8, 8))
        ttk.Button(bar, text="连接", style="Send.TButton", command=self.connect_ssh).pack(side="left")
        ttk.Button(bar, text="断开", style="Gear.TButton", command=self.disconnect_ssh).pack(side="left", padx=(8, 0))
        ttk.Button(bar, text="刷新", style="Gear.TButton", command=self.refresh_remote_list).pack(side="left", padx=(8, 0))
        ttk.Label(bar, textvariable=self.ssh_status_var, style="Plain.TLabel").pack(side="right")

        body = ttk.Frame(left, style="Panel.TFrame")
        body.grid(row=3, column=0, sticky="nsew")
        body.columnconfigure(0, weight=3)
        body.columnconfigure(1, weight=6)
        body.rowconfigure(0, weight=1)

        files = ttk.Frame(body, style="Card.TFrame", padding=8)
        files.grid(row=0, column=0, sticky="nsew", padx=(0, 8))
        files.columnconfigure(0, weight=1)
        files.rowconfigure(2, weight=1)
        ttk.Label(files, text="远程文件", style="Name.TLabel").grid(row=0, column=0, sticky="w")
        ttk.Label(files, textvariable=self.remote_path_var, style="Hint.TLabel").grid(row=1, column=0, sticky="w", pady=(2, 6))
        self.remote_listbox = tk.Listbox(files, bg="#151515", fg="#f2ece1", selectbackground="#f6a21a", selectforeground="#1a1408", bd=0, highlightthickness=0, exportselection=False, font=("Consolas", 10))
        self.remote_listbox.grid(row=2, column=0, sticky="nsew")
        self.remote_listbox.bind("<Double-Button-1>", self.on_remote_double_click)

        term = ttk.Frame(body, style="Card.TFrame", padding=8)
        term.grid(row=0, column=1, sticky="nsew")
        term.columnconfigure(0, weight=1)
        term.rowconfigure(1, weight=1)
        ttk.Label(term, text="终端", style="Name.TLabel").grid(row=0, column=0, sticky="w")
        self.terminal = tk.Text(term, bg="#101010", fg="#ece6d9", insertbackground="#ece6d9", bd=0, highlightthickness=0, wrap="word", font=("Consolas", 10), undo=True, autoseparators=True)
        self.terminal.grid(row=1, column=0, sticky="nsew", pady=(6, 0))
        self.terminal.bind("<KeyPress>", self.on_terminal_key)
        self.terminal.bind("<ButtonRelease-1>", self.on_terminal_click)
        self.terminal.bind("<Control-c>", self.on_terminal_interrupt)
        self.terminal.bind("<Control-C>", self.on_terminal_interrupt)
        self.terminal.bind("<Control-v>", self.on_terminal_block_plain_paste)
        self.terminal.bind("<Control-V>", self.on_terminal_block_plain_paste)
        self.terminal.bind("<Control-Shift-c>", self.on_terminal_copy)
        self.terminal.bind("<Control-Shift-C>", self.on_terminal_copy)
        self.terminal.bind("<Control-Shift-v>", self.on_terminal_paste)
        self.terminal.bind("<Control-Shift-V>", self.on_terminal_paste)
        self.terminal_input_start = self.terminal.index("end-1c")
        self._terminal_append("[SSH] disconnected\n")

    def _build_param_panel(self, parent):
        right = ttk.Frame(parent, style="Panel.TFrame", padding=10)
        right.grid(row=0, column=1, sticky="nsew")
        right.columnconfigure(0, weight=1)
        ttk.Label(right, text="参数", style="Section.TLabel").grid(row=0, column=0, sticky="w", pady=(0, 8))
        body = ttk.Frame(right, style="Panel.TFrame")
        body.grid(row=1, column=0, sticky="nsew")
        body.columnconfigure(0, weight=1)
        self.param_rows = {}
        params = [("target_speed", self.target_speed_var, self.param_configs["target_speed"], int), ("p_l", self.p_l_var, self.param_configs["p_l"], float), ("i_l", self.i_l_var, self.param_configs["i_l"], float), ("d_l", self.d_l_var, self.param_configs["d_l"], float), ("p_r", self.p_r_var, self.param_configs["p_r"], float), ("i_r", self.i_r_var, self.param_configs["i_r"], float), ("d_r", self.d_r_var, self.param_configs["d_r"], float), ("camera_kp", self.camera_kp_var, self.param_configs["camera_kp"], float)]
        for idx, item in enumerate(params):
            row = ParamRow(body, *item)
            row.grid(row=idx, column=0, sticky="ew", pady=4)
            self.param_rows[item[0]] = row
        footer = ttk.Frame(right, style="Panel.TFrame")
        footer.grid(row=2, column=0, sticky="ew", pady=(8, 0))
        footer.columnconfigure(0, weight=1)
        footer.columnconfigure(1, weight=1)
        box = ttk.Frame(footer, style="Status.TFrame", padding=(12, 8))
        box.grid(row=0, column=0, columnspan=2, sticky="ew")
        ttk.Label(box, text="TCP", style="StatusHead.TLabel").pack(anchor="w")
        ttk.Label(box, textvariable=self.tcp_status_var, style="StatusText.TLabel").pack(anchor="w", pady=(3, 0))
        ttk.Button(footer, text="手动保存", style="Gear.TButton", command=self.save_current_params).grid(row=1, column=0, sticky="ew", pady=(8, 0), padx=(0, 4))
        ttk.Button(footer, text="发送参数", style="Send.TButton", command=self.send_params).grid(row=1, column=1, sticky="ew", pady=(8, 0), padx=(4, 0))

    def _bind_drag(self, widget):
        def start(event):
            self.root._drag_x = event.x
            self.root._drag_y = event.y
        def move(event):
            self.root.geometry(f"+{event.x_root - getattr(self.root, '_drag_x', 0)}+{event.y_root - getattr(self.root, '_drag_y', 0)}")
        widget.bind("<ButtonPress-1>", start)
        widget.bind("<B1-Motion>", move)

    def _shutdown(self):
        self.disconnect_ssh()
        self.root.destroy()

    def _update_status(self):
        if is_connected and client_address:
            self.tcp_status_var.set(f"Connected: {client_address[0]}:{client_address[1]}")
        else:
            self.tcp_status_var.set("Waiting for TCP client...")
        self.local_ip_var.set(f"本机地址: {get_local_ip(self.ssh_host_var.get().strip() or '10.20.235.97')}")
        self.root.after(1000, self._update_status)

    def _terminal_append(self, text):
        pending = self._terminal_input()
        self.terminal.delete(self.terminal_input_start, "end-1c")
        self.terminal.insert("end-1c", text)
        self.terminal_input_start = self.terminal.index("end-1c")
        self.terminal.insert("end-1c", pending)
        self.terminal.mark_set("insert", "end-1c")
        self.terminal.see("end-1c")

    def _terminal_input(self):
        return self.terminal.get(self.terminal_input_start, "end-1c")

    def _terminal_commit_line(self):
        self.terminal.insert("end-1c", "\n")
        self.terminal_input_start = self.terminal.index("end-1c")
        self.terminal.mark_set("insert", "end-1c")
        self.terminal.see("end-1c")

    def _replace_terminal_input(self, text):
        self.terminal.delete(self.terminal_input_start, "end-1c")
        self.terminal.insert("end-1c", text)
        self.terminal.mark_set("insert", "end-1c")
        self.terminal.see("end-1c")

    def _terminal_has_selection(self):
        return bool(self.terminal.tag_ranges(tk.SEL))

    def _terminal_selection_inside_input(self):
        if not self._terminal_has_selection():
            return False
        return self.terminal.compare("sel.first", ">=", self.terminal_input_start)

    def on_terminal_click(self, _event=None):
        def fix_cursor():
            if not self._terminal_has_selection() and self.terminal.compare("insert", "<", self.terminal_input_start):
                self.terminal.mark_set("insert", "end-1c")
        self.root.after(1, fix_cursor)

    def on_terminal_interrupt(self, _event=None):
        if self.shell_channel is not None:
            try:
                self.shell_channel.send("\x03")
            except Exception:
                pass
        return "break"

    def on_terminal_block_plain_paste(self, _event=None):
        return "break"

    def on_terminal_copy(self, _event=None):
        if self._terminal_has_selection():
            try:
                self.root.clipboard_clear()
                self.root.clipboard_append(self.terminal.get("sel.first", "sel.last"))
            except Exception:
                pass
        return "break"

    def on_terminal_paste(self, _event=None):
        try:
            text = self.root.clipboard_get()
        except Exception:
            return "break"
        self.history_index = None
        if self._terminal_selection_inside_input():
            self.terminal.delete("sel.first", "sel.last")
        elif self.terminal.compare("insert", "<", self.terminal_input_start):
            self.terminal.mark_set("insert", "end-1c")
        self.terminal.insert("insert", text)
        return "break"

    def on_terminal_key(self, event):
        if self.shell_channel is None:
            return "break"
        if event.state & 0x4:
            return "break"
        if event.keysym == "BackSpace":
            if self._terminal_selection_inside_input():
                self.terminal.delete("sel.first", "sel.last")
                self.history_index = None
                return "break"
            if self.terminal.compare("insert", "<=", self.terminal_input_start):
                return "break"
            self.terminal.delete("insert-1c", "insert")
            self.history_index = None
            return "break"
        if event.keysym == "Delete":
            if self._terminal_selection_inside_input():
                self.terminal.delete("sel.first", "sel.last")
                self.history_index = None
                return "break"
            if self.terminal.compare("insert", "<", self.terminal_input_start):
                return "break"
            self.terminal.delete("insert", "insert+1c")
            self.history_index = None
            return "break"
        if event.keysym == "Return":
            cmd = self._terminal_input()
            try:
                self.shell_channel.send(cmd + "\n")
            except Exception as exc:
                messagebox.showerror("SSH send failed", str(exc))
            if cmd.strip():
                self._remember_command(cmd)
            self.history_index = None
            self._terminal_commit_line()
            return "break"
        if event.keysym == "Up":
            if not self.command_history:
                return "break"
            if self.history_index is None:
                self.history_index = 0
            elif self.history_index < len(self.command_history) - 1:
                self.history_index += 1
            self._replace_terminal_input(self.command_history[self.history_index])
            return "break"
        if event.keysym == "Down":
            if self.history_index is None:
                return "break"
            if self.history_index > 0:
                self.history_index -= 1
                self._replace_terminal_input(self.command_history[self.history_index])
            else:
                self.history_index = None
                self._replace_terminal_input("")
            return "break"
        if event.keysym == "Home":
            self.terminal.mark_set("insert", self.terminal_input_start)
            return "break"
        if event.keysym == "Left" and self.terminal.compare("insert", "<=", self.terminal_input_start):
            return "break"
        if event.keysym in {"Prior", "Next"} and self.terminal.compare("insert", "<", self.terminal_input_start):
            return "break"
        if event.keysym == "Right":
            return None
        if len(event.char) == 1 and event.char >= " ":
            self.history_index = None
            if self._terminal_selection_inside_input():
                self.terminal.delete("sel.first", "sel.last")
            elif self.terminal.compare("insert", "<", self.terminal_input_start):
                self.terminal.mark_set("insert", "end-1c")
            self.terminal.insert("insert", event.char)
            return "break"
        return None

    def _remember_command(self, cmd):
        text = cmd.strip()
        if not text:
            return
        self.command_history = [item for item in self.command_history if item != text]
        self.command_history.insert(0, text)
        self.command_history = self.command_history[:MAX_COMMAND_HISTORY]
        save_command_history(self.command_history)

    def connect_ssh(self):
        if self.ssh_client is not None:
            self.disconnect_ssh()
        try:
            host = self.ssh_host_var.get().strip()
            port = int(self.ssh_port_var.get().strip())
            user = self.ssh_user_var.get().strip()
            password = self.ssh_password_var.get()
            if not host or not user:
                raise ValueError("Host and user are required")
            sock = socket.create_connection((host, port), timeout=8)
            transport = paramiko.Transport(sock)
            transport.start_client(timeout=8)
            try:
                transport.auth_none(user)
            except paramiko.BadAuthenticationType:
                pass
            except paramiko.AuthenticationException:
                pass
            except paramiko.SSHException:
                pass
            if not transport.is_authenticated():
                if password:
                    transport.auth_password(user, password)
                else:
                    raise paramiko.AuthenticationException("Server rejected empty authentication")
            if not transport.is_authenticated():
                raise paramiko.AuthenticationException("Authentication failed")
            self.ssh_client = transport
            channel = transport.open_session()
            channel.get_pty()
            channel.invoke_shell()
            channel.settimeout(0.2)
            self.shell_channel = channel
            sftp_note = ""
            try:
                self.sftp_client = paramiko.SFTPClient.from_transport(transport)
                self.remote_cwd = self.sftp_client.normalize(".")
            except Exception:
                self.sftp_client = None
                self.remote_cwd = self._get_remote_pwd()
                sftp_note = " (file browser shell mode)"
            self.ssh_status_var.set(f"Connected: {host}")
            self._terminal_append(f"\n[SSH] connected to {user}@{host}:{port}{sftp_note}\n")
            self.refresh_remote_list()
            threading.Thread(target=self._read_ssh, daemon=True).start()
            self.terminal.focus_set()
        except Exception as exc:
            self.disconnect_ssh()
            messagebox.showerror("SSH connect failed", str(exc))

    def disconnect_ssh(self):
        if self.shell_channel is not None:
            try:
                self.shell_channel.close()
            except Exception:
                pass
        if self.sftp_client is not None:
            try:
                self.sftp_client.close()
            except Exception:
                pass
        if self.ssh_client is not None:
            try:
                self.ssh_client.close()
            except Exception:
                pass
        self.shell_channel = None
        self.sftp_client = None
        self.ssh_client = None
        self.remote_items = []
        self.remote_listbox.delete(0, tk.END)
        self.remote_path_var.set("Not connected")
        self.ssh_status_var.set("Disconnected")

    def _read_ssh(self):
        chan = self.shell_channel
        while chan is not None and not chan.closed:
            try:
                if chan.recv_ready():
                    data = chan.recv(4096)
                    if not data:
                        break
                    def push_output(raw=data):
                        chunk = raw.decode("utf-8", errors="ignore").replace("\r\n", "\n").replace("\r", "\n")
                        chunk = ANSI_ESCAPE_RE.sub("", chunk)
                        self._terminal_append(chunk)
                    self.root.after(0, push_output)
                else:
                    time.sleep(0.05)
            except Exception:
                break
        self.root.after(0, lambda: self.ssh_status_var.set("Disconnected"))

    def _exec_remote(self, command, timeout=8):
        if self.ssh_client is None:
            raise RuntimeError("SSH is not connected")
        chan = self.ssh_client.open_session()
        chan.settimeout(timeout)
        chan.exec_command(command)
        chunks = []
        err_chunks = []
        while True:
            if chan.recv_ready():
                chunks.append(chan.recv(4096))
            if chan.recv_stderr_ready():
                err_chunks.append(chan.recv_stderr(4096))
            if chan.exit_status_ready():
                while chan.recv_ready():
                    chunks.append(chan.recv(4096))
                while chan.recv_stderr_ready():
                    err_chunks.append(chan.recv_stderr(4096))
                break
            time.sleep(0.05)
        status = chan.recv_exit_status()
        chan.close()
        stdout = b"".join(chunks).decode("utf-8", errors="ignore")
        stderr = b"".join(err_chunks).decode("utf-8", errors="ignore")
        if status != 0:
            raise RuntimeError(stderr.strip() or stdout.strip() or f"Remote command failed: {status}")
        return stdout

    def _get_remote_pwd(self):
        try:
            return self._exec_remote("pwd").strip() or "/"
        except Exception:
            return "/"

    def _refresh_remote_list_shell(self):
        current = self.remote_cwd or "/"
        quoted = shlex.quote(current)
        output = self._exec_remote(f"cd {quoted} && pwd && ls -1Ap")
        lines = output.splitlines()
        current_dir = lines[0].strip() if lines else current
        items = []
        if current_dir != "/":
            parent = current_dir.rsplit("/", 1)[0] or "/"
            items.append(("..", parent, True))
        for raw_name in lines[1:]:
            name = raw_name.strip()
            if not name:
                continue
            is_dir = name.endswith("/")
            clean_name = name[:-1] if is_dir else name
            path = f"{current_dir.rstrip('/')}/{clean_name}" if current_dir != "/" else f"/{clean_name}"
            items.append((clean_name, path, is_dir))
        self.remote_cwd = current_dir
        self.remote_items = items
        self.remote_path_var.set(f"{self.remote_cwd} (shell)")
        self.remote_listbox.delete(0, tk.END)
        for name, _path, is_dir in items:
            self.remote_listbox.insert(tk.END, ("[DIR] " if is_dir else "      ") + name)

    def refresh_remote_list(self):
        if self.ssh_client is None:
            return
        if self.sftp_client is None:
            try:
                self._refresh_remote_list_shell()
            except Exception as exc:
                messagebox.showerror("Refresh failed", str(exc))
            return
        try:
            items = []
            if self.remote_cwd != "/":
                parent = self.remote_cwd.rsplit("/", 1)[0] or "/"
                items.append(("..", parent, True))
            listing = self.sftp_client.listdir_attr(self.remote_cwd)
            listing.sort(key=lambda item: (not stat.S_ISDIR(item.st_mode), item.filename.lower()))
            for attr in listing:
                path = f"{self.remote_cwd.rstrip('/')}/{attr.filename}" if self.remote_cwd != "/" else f"/{attr.filename}"
                items.append((attr.filename, path, stat.S_ISDIR(attr.st_mode)))
            self.remote_items = items
            self.remote_path_var.set(self.remote_cwd)
            self.remote_listbox.delete(0, tk.END)
            for name, _path, is_dir in items:
                self.remote_listbox.insert(tk.END, ("[DIR] " if is_dir else "      ") + name)
        except Exception as exc:
            messagebox.showerror("Refresh failed", str(exc))

    def on_remote_double_click(self, _event=None):
        sel = self.remote_listbox.curselection()
        if not sel:
            return
        name, path, is_dir = self.remote_items[sel[0]]
        if is_dir:
            self.remote_cwd = path
            self.refresh_remote_list()
            return
        command = f"python3 '{path}'" if path.endswith(".py") else (f"bash '{path}'" if path.endswith(".sh") else path)
        self._replace_terminal_input(command)
        self.on_terminal_key(type("Dummy", (), {"state": 0, "keysym": "Return"})())

    def send_params(self):
        values = {
            "target_speed": int(self.target_speed_var.get()),
            "p_l": float(self.p_l_var.get()),
            "i_l": float(self.i_l_var.get()),
            "d_l": float(self.d_l_var.get()),
            "p_r": float(self.p_r_var.get()),
            "i_r": float(self.i_r_var.get()),
            "d_r": float(self.d_r_var.get()),
            "camera_kp": float(self.camera_kp_var.get()),
        }
        if send_pid_packet(values):
            add_history(values, self.snapshot_param_configs(), permanent=False)
            if self.shell_channel is not None:
                self.terminal.focus_set()
                self.terminal.mark_set("insert", "end-1c")

    def current_values(self):
        return {
            "target_speed": int(self.target_speed_var.get()),
            "p_l": float(self.p_l_var.get()),
            "i_l": float(self.i_l_var.get()),
            "d_l": float(self.d_l_var.get()),
            "p_r": float(self.p_r_var.get()),
            "i_r": float(self.i_r_var.get()),
            "d_r": float(self.d_r_var.get()),
            "camera_kp": float(self.camera_kp_var.get()),
        }

    def save_current_params(self):
        add_history(self.current_values(), self.snapshot_param_configs(), permanent=True)

    def snapshot_param_configs(self):
        return {
            name: {
                "step": config["step"],
                "min_val": config["min_val"],
                "max_val": config["max_val"],
            }
            for name, config in self.param_configs.items()
        }

    def apply_param_configs(self, saved_configs):
        if not saved_configs:
            return
        for name, saved in saved_configs.items():
            if name not in self.param_configs:
                continue
            config = self.param_configs[name]
            for key in ("step", "min_val", "max_val"):
                if key in saved:
                    config[key] = saved[key]
            row = self.param_rows.get(name)
            if row is not None:
                row.refresh_config(clamp_value=False)

    def apply_history(self, entry):
        self.apply_param_configs(entry.get("param_configs"))
        self.target_speed_var.set(int(entry["target_speed"]))
        self.p_l_var.set(float(entry["p_l"]))
        self.i_l_var.set(float(entry["i_l"]))
        self.d_l_var.set(float(entry["d_l"]))
        self.p_r_var.set(float(entry["p_r"]))
        self.i_r_var.set(float(entry["i_r"]))
        self.d_r_var.set(float(entry["d_r"]))
        self.camera_kp_var.set(float(entry["camera_kp"]))

    def open_history_window(self):
        history = load_history()
        win = tk.Toplevel(self.root)
        win.title("History")
        win.geometry("700x480")
        win.configure(bg="#161616")
        win.transient(self.root)
        frame = ttk.Frame(win, style="Root.TFrame", padding=12)
        frame.pack(fill="both", expand=True)
        frame.columnconfigure(1, weight=1)
        frame.rowconfigure(2, weight=1)
        ttk.Label(frame, text="History", style="Section.TLabel").grid(row=0, column=0, columnspan=2, sticky="w", pady=(0, 10))
        mode_var = tk.StringVar(value="permanent")
        mode_bar = ttk.Frame(frame, style="Root.TFrame")
        mode_bar.grid(row=0, column=1, sticky="e", pady=(0, 10))
        tk.Radiobutton(mode_bar, text="永久", variable=mode_var, value="permanent", bg="#161616", fg="#f4ead7", activebackground="#161616", activeforeground="#ffffff", selectcolor="#2a2a2a", highlightthickness=0, bd=0).pack(side="left")
        tk.Radiobutton(mode_bar, text="临时", variable=mode_var, value="temporary", bg="#161616", fg="#f4ead7", activebackground="#161616", activeforeground="#ffffff", selectcolor="#2a2a2a", highlightthickness=0, bd=0).pack(side="left", padx=(8, 0))
        date_list = tk.Listbox(frame, bg="#1f1f1f", fg="#f4ead7", selectbackground="#f6a21a", selectforeground="#1a1408", bd=0, highlightthickness=0, exportselection=False)
        detail_list = tk.Listbox(frame, bg="#1f1f1f", fg="#f4ead7", selectbackground="#f6a21a", selectforeground="#1a1408", bd=0, highlightthickness=0, exportselection=False)
        detail_text = tk.Text(frame, bg="#121212", fg="#f4ead7", insertbackground="#f4ead7", bd=0, highlightthickness=0, wrap="word", font=("Consolas", 10))
        date_list.grid(row=1, column=0, sticky="nsw", padx=(0, 10))
        detail_list.grid(row=1, column=1, sticky="nsew", pady=(0, 10))
        detail_text.grid(row=2, column=0, columnspan=2, sticky="nsew")
        bar = ttk.Frame(frame, style="Root.TFrame")
        bar.grid(row=3, column=0, columnspan=2, sticky="ew", pady=(10, 0))
        visible_dates = []
        visible_entries = []
        selected = {"date": None, "index": None}

        def row_title(entry):
            note = entry.get("note", "").strip()
            prefix = "[永久]" if entry.get("permanent", True) else "[临时]"
            return f"{prefix} {entry['time']} | {note}" if note else f"{prefix} {entry['time']}"

        def filtered_entries(date_key):
            want_permanent = mode_var.get() == "permanent"
            return [
                entry
                for entry in history.get(date_key, [])
                if bool(entry.get("permanent", True)) == want_permanent
            ]

        def current_entry():
            if selected["date"] is None or selected["index"] is None:
                return None
            items = visible_entries[date_list.curselection()[0]] if date_list.curselection() else []
            if 0 <= selected["index"] < len(items):
                return items[selected["index"]]
            return None

        def persist_entry(updated_entry):
            date_key = selected["date"]
            if date_key is None:
                return
            date_items = history.get(date_key, [])
            for idx, item in enumerate(date_items):
                if item is updated_entry:
                    date_items[idx] = updated_entry
                    update_history_entry(date_key, idx, updated_entry)
                    break

        def show_detail(_event=None):
            detail_text.delete("1.0", tk.END)
            if not date_list.curselection() or not detail_list.curselection():
                selected["date"] = None
                selected["index"] = None
                return
            date_key = visible_dates[date_list.curselection()[0]]
            idx = detail_list.curselection()[0]
            selected["date"] = date_key
            selected["index"] = idx
            detail_text.insert("1.0", history_text(visible_entries[date_list.curselection()[0]][idx]))

        def show_entries(_event=None):
            detail_list.delete(0, tk.END)
            detail_text.delete("1.0", tk.END)
            if not date_list.curselection():
                return
            idx = date_list.curselection()[0]
            date_key = visible_dates[idx]
            for item in visible_entries[idx]:
                detail_list.insert(tk.END, row_title(item))
            if visible_entries[idx]:
                detail_list.selection_set(0)
                show_detail()

        def refresh_dates(*_args):
            nonlocal visible_dates, visible_entries
            date_list.delete(0, tk.END)
            detail_list.delete(0, tk.END)
            detail_text.delete("1.0", tk.END)
            selected["date"] = None
            selected["index"] = None
            visible_dates = []
            visible_entries = []
            for date_key in sorted(history.keys(), reverse=True):
                items = filtered_entries(date_key)
                if not items:
                    continue
                visible_dates.append(date_key)
                visible_entries.append(items)
                date_list.insert(tk.END, f"{date_key} ({len(items)})")
            if visible_dates:
                date_list.selection_set(0)
                show_entries()
            else:
                detail_text.insert("1.0", "No history")

        def restore():
            entry = current_entry()
            if entry is not None:
                self.apply_history(entry)

        def note():
            entry = current_entry()
            if entry is None:
                return
            value = simpledialog.askstring("Note", "Edit note:", initialvalue=entry.get("note", ""), parent=win)
            if value is None:
                return
            entry["note"] = value.strip()
            persist_entry(entry)
            current_items = visible_entries[date_list.curselection()[0]]
            current_items[selected["index"]] = entry
            detail_list.delete(selected["index"])
            detail_list.insert(selected["index"], row_title(entry))
            detail_list.selection_set(selected["index"])
            show_detail()

        def make_permanent():
            entry = current_entry()
            if entry is None or entry.get("permanent", False):
                return
            entry["permanent"] = True
            persist_entry(entry)
            refresh_dates()

        ttk.Button(bar, text="Restore", style="Send.TButton", command=restore).pack(side="left")
        ttk.Button(bar, text="Note", style="Gear.TButton", command=note).pack(side="left", padx=(8, 0))
        ttk.Button(bar, text="设为永久", style="Gear.TButton", command=make_permanent).pack(side="left", padx=(8, 0))
        date_list.bind("<<ListboxSelect>>", show_entries)
        detail_list.bind("<<ListboxSelect>>", show_detail)
        mode_var.trace_add("write", refresh_dates)
        refresh_dates()

    def run(self):
        self.root.mainloop()


def main():
    App().run()


if __name__ == "__main__":
    main()
