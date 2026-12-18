#!/usr/bin/env python3
"""Small tkinter GUI wrapper around tools/modkit.py (extract ROM -> workspace, build mod)."""

from __future__ import annotations

import contextlib
import os
import queue
import subprocess
import sys
import threading
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))


def sanitize_mod_folder(name: str) -> str:
    """Lowercase, spaces -> '_', keep only [A-Za-z0-9._-]."""
    s = (name or "").strip().lower().replace(" ", "_")
    return "".join(ch for ch in s if ch.isalnum() or ch in "._-")


def default_workspace_for(rom_path) -> object:
    """Default workspace path next to the ROM: <rom folder>/<rom stem>_modkit."""
    p = Path(rom_path)
    result = p.parent / f"{p.stem}_modkit"
    if isinstance(rom_path, str):
        return str(result)
    return result


def default_mod_dir(workspace, name: str) -> object:
    """Default mod output dir: <workspace parent>/mods/<sanitized name>."""
    ws = Path(workspace)
    folder = sanitize_mod_folder(name) or "mod"
    result = ws.parent / "mods" / folder
    if isinstance(workspace, str):
        return str(result)
    return result


def open_in_explorer(path) -> None:
    p = str(path)
    try:
        if sys.platform.startswith("win"):
            os.startfile(p)  # type: ignore[attr-defined]
        elif sys.platform == "darwin":
            subprocess.Popen(["open", p])
        else:
            subprocess.Popen(["xdg-open", p])
    except Exception:
        pass


class _QueueWriter:
    def __init__(self, q: "queue.Queue"):
        self.q = q

    def write(self, s: str) -> int:
        if s:
            self.q.put(s)
        return len(s) if s else 0

    def flush(self) -> None:
        pass


def run_gui(initial_rom=None, initial_workspace=None, smoke_test: bool = False) -> int:
    try:
        import tkinter as tk
        from tkinter import ttk, filedialog, messagebox
    except Exception as exc:  # pragma: no cover - depends on environment
        print(f"tkinter unavailable: {exc}", file=sys.stderr)
        return 1

    root = tk.Tk()
    root.title("Four Swords Recomp \u2013 Modkit")
    root.geometry("760x600")
    root.minsize(640, 500)

    app = _App(root, tk, ttk, filedialog, messagebox, initial_rom, initial_workspace)

    if smoke_test:
        root.update()
        root.destroy()
        print("gui ok")
        return 0

    root.mainloop()
    return 0


class _App:
    def __init__(self, root, tk, ttk, filedialog, messagebox, initial_rom, initial_workspace):
        self.root = root
        self.tk = tk
        self.ttk = ttk
        self.filedialog = filedialog
        self.messagebox = messagebox
        self.busy = False
        self._moddir_manual = False
        self._refreshing = False
        self.log_queue = None

        self.rom_var = tk.StringVar(value=initial_rom or "")
        self.ws_var = tk.StringVar(value=initial_workspace or "")
        self.name_var = tk.StringVar(value="My Mod")
        self.author_var = tk.StringVar(value="Modder")
        self.moddir_var = tk.StringVar(value="")
        self.status_var = tk.StringVar(value="Ready")

        if initial_rom and not initial_workspace:
            self.ws_var.set(default_workspace_for(initial_rom))

        self._build_ui()
        self._wire_traces()
        self._refresh_mod_dir()

    def _build_ui(self):
        tk = self.tk
        ttk = self.ttk
        root = self.root

        pad = 8
        container = ttk.Frame(root, padding=pad)
        container.pack(fill="both", expand=True)

        # Step 1
        s1 = ttk.LabelFrame(container, text="Step 1 \u2013 Extract your ROM into an editable workspace", padding=pad)
        s1.pack(fill="x", pady=(0, pad))

        ttk.Label(s1, text="ROM file (.nds):").grid(row=0, column=0, sticky="w")
        ttk.Entry(s1, textvariable=self.rom_var).grid(row=0, column=1, sticky="ew", padx=(4, 4))
        ttk.Button(s1, text="Browse...", command=self.on_browse_rom).grid(row=0, column=2)
        ttk.Label(s1, text="Your own legal dump is required. The ROM file is never modified.", foreground="#555").grid(
            row=1, column=0, columnspan=3, sticky="w", pady=(2, 6)
        )

        ttk.Label(s1, text="Workspace folder:").grid(row=2, column=0, sticky="w")
        ttk.Entry(s1, textvariable=self.ws_var).grid(row=2, column=1, sticky="ew", padx=(4, 4))
        ttk.Button(s1, text="Browse...", command=self.on_browse_ws).grid(row=2, column=2)
        ttk.Label(s1, text="Where the editable copy of your ROM will be created.", foreground="#555").grid(
            row=3, column=0, columnspan=3, sticky="w", pady=(2, 6)
        )

        self.extract_btn = ttk.Button(s1, text="Extract ROM to workspace", command=self.on_extract)
        self.extract_btn.grid(row=4, column=0, columnspan=3, sticky="w")
        ttk.Label(s1, text="This takes about 3 minutes.", foreground="#555").grid(
            row=5, column=0, columnspan=3, sticky="w", pady=(2, 0)
        )
        s1.columnconfigure(1, weight=1)

        # Step 2
        s2 = ttk.LabelFrame(container, text="Step 2 \u2013 Edit your files", padding=pad)
        s2.pack(fill="x", pady=(0, pad))
        self.open_edit_btn = ttk.Button(s2, text="Open edit folder", command=self.on_open_edit)
        self.open_edit_btn.pack(side="left", padx=(0, 6))
        self.open_ws_btn = ttk.Button(s2, text="Open workspace folder", command=self.on_open_ws)
        self.open_ws_btn.pack(side="left")
        ttk.Label(s2, text="Edit the files under <workspace>/edit/, then build.", foreground="#555").pack(
            side="left", padx=(10, 0)
        )

        # Step 3
        s3 = ttk.LabelFrame(container, text="Step 3 \u2013 Build a mod from your edits", padding=pad)
        s3.pack(fill="x", pady=(0, pad))

        ttk.Label(s3, text="Mod name:").grid(row=0, column=0, sticky="w")
        ttk.Entry(s3, textvariable=self.name_var).grid(row=0, column=1, sticky="ew", padx=(4, 4))
        ttk.Label(s3, text="Author:").grid(row=1, column=0, sticky="w")
        ttk.Entry(s3, textvariable=self.author_var).grid(row=1, column=1, sticky="ew", padx=(4, 4))

        ttk.Label(s3, text="Mod folder:").grid(row=2, column=0, sticky="w")
        self.moddir_entry = ttk.Entry(s3, textvariable=self.moddir_var)
        self.moddir_entry.grid(row=2, column=1, sticky="ew", padx=(4, 4))
        self.moddir_entry.bind("<KeyRelease>", lambda e: setattr(self, "_moddir_manual", True))
        ttk.Button(s3, text="Browse...", command=self.on_browse_moddir).grid(row=2, column=2)

        self.build_btn = ttk.Button(s3, text="Build mod", command=self.on_build)
        self.build_btn.grid(row=3, column=0, columnspan=3, sticky="w", pady=(6, 0))
        ttk.Label(
            s3, text="Copy the resulting folder into the game's mods/ folder (or use the in-game Mods menu \u2192 Open mods folder).",
            foreground="#555",
        ).grid(row=4, column=0, columnspan=3, sticky="w", pady=(2, 0))
        s3.columnconfigure(1, weight=1)

        # Log
        log_frame = ttk.LabelFrame(container, text="Log", padding=pad)
        log_frame.pack(fill="both", expand=True, pady=(0, pad))

        self.log = tk.Text(log_frame, height=10, wrap="word", font=("Consolas", 9))
        self.log.pack(side="left", fill="both", expand=True)
        sb = ttk.Scrollbar(log_frame, command=self.log.yview)
        sb.pack(side="right", fill="y")
        self.log.config(yscrollcommand=sb.set, state="disabled")

        status_bar = ttk.Frame(container)
        status_bar.pack(fill="x")
        ttk.Label(status_bar, textvariable=self.status_var).pack(side="left")

        self._update_folder_buttons()

    def _wire_traces(self):
        self.ws_var.trace_add("write", lambda *a: self._on_ws_changed())
        self.name_var.trace_add("write", lambda *a: self._refresh_mod_dir())

    def _on_ws_changed(self):
        self._refresh_mod_dir()
        self._update_folder_buttons()

    def _refresh_mod_dir(self):
        if self._moddir_manual or self._refreshing:
            return
        ws = self.ws_var.get().strip()
        if not ws:
            return
        name = self.name_var.get().strip() or "My Mod"
        self._refreshing = True
        self.moddir_var.set(default_mod_dir(ws, name))
        self._refreshing = False

    def _update_folder_buttons(self):
        ws = self.ws_var.get().strip()
        edit_ok = bool(ws) and (Path(ws) / "edit").is_dir()
        ws_ok = bool(ws) and Path(ws).is_dir()
        try:
            self.open_edit_btn.config(state="normal" if edit_ok else "disabled")
            self.open_ws_btn.config(state="normal" if ws_ok else "disabled")
        except Exception:
            pass

    def on_browse_rom(self):
        path = self.filedialog.askopenfilename(
            title="Select ROM", filetypes=[("NDS ROM", "*.nds"), ("All files", "*.*")]
        )
        if path:
            self.rom_var.set(path)
            if not self.ws_var.get().strip():
                self.ws_var.set(default_workspace_for(path))

    def on_browse_ws(self):
        d = self.filedialog.askdirectory(title="Select workspace folder")
        if d:
            self.ws_var.set(d)

    def on_browse_moddir(self):
        d = self.filedialog.askdirectory(title="Select mod folder")
        if d:
            self._moddir_manual = True
            self.moddir_var.set(d)

    def on_open_edit(self):
        ws = self.ws_var.get().strip()
        if ws:
            open_in_explorer(Path(ws) / "edit")

    def on_open_ws(self):
        ws = self.ws_var.get().strip()
        if ws:
            open_in_explorer(ws)

    def on_extract(self):
        if self.busy:
            return
        rom = self.rom_var.get().strip()
        ws = self.ws_var.get().strip()
        if not rom or not Path(rom).is_file():
            self.messagebox.showerror("Error", "Please choose a valid ROM file (.nds).")
            return
        if not ws:
            self.messagebox.showerror("Error", "Please choose a workspace folder.")
            return
        ws_path = Path(ws)
        if ws_path.exists() and (ws_path / "manifest.json").is_file():
            if not self.messagebox.askyesno(
                "Re-extract?", "This workspace already has a manifest.json. Re-extract and overwrite?"
            ):
                return
        self.start_worker(self._extract_task, rom, ws)

    def _extract_task(self, rom, ws):
        import modkit

        modkit.dump_workspace(Path(rom), Path(ws))

    def on_build(self):
        if self.busy:
            return
        ws = self.ws_var.get().strip()
        name = self.name_var.get().strip() or "My Mod"
        author = self.author_var.get().strip() or "Modder"
        moddir = self.moddir_var.get().strip()
        if not ws:
            self.messagebox.showerror("Error", "Please choose a workspace folder.")
            return
        if not (Path(ws) / "manifest.json").is_file():
            self.messagebox.showerror("Error", "manifest.json not found in workspace. Extract a ROM first.")
            return
        if not name:
            self.messagebox.showerror("Error", "Mod name is required.")
            return
        if not moddir:
            self.messagebox.showerror("Error", "Mod folder is required.")
            return
        self.start_worker(self._build_task, ws, moddir, name, author)

    def _build_task(self, ws, moddir, name, author):
        import modkit

        rc = modkit.build_mod(Path(ws), Path(moddir), name, author)
        if rc != 0:
            raise RuntimeError(f"build_mod returned {rc}")

    def start_worker(self, target, *args):
        self.busy = True
        self._set_busy(True)
        self.status_var.set("Working...")
        self.log_queue = queue.Queue()
        self._poll()

        def worker():
            q = self.log_queue
            writer = _QueueWriter(q)
            try:
                with contextlib.redirect_stdout(writer), contextlib.redirect_stderr(writer):
                    target(*args)
                q.put(("done", None))
            except Exception as exc:
                import traceback

                text = f"{type(exc).__name__}: {exc}\n{traceback.format_exc()}"
                q.put(("error", text))

        threading.Thread(target=worker, daemon=True).start()

    def _poll(self):
        if self.log_queue is None:
            return
        q = self.log_queue
        try:
            while True:
                msg = q.get_nowait()
                if isinstance(msg, tuple):
                    kind, payload = msg
                    if kind == "done":
                        self._finish_success()
                        return
                    if kind == "error":
                        self._finish_error(payload)
                        return
                else:
                    self._append_log(msg)
        except queue.Empty:
            pass
        if self.busy:
            self.root.after(100, self._poll)

    def _append_log(self, text):
        self.log.config(state="normal")
        self.log.insert("end", text)
        self.log.see("end")
        self.log.config(state="disabled")

    def _set_busy(self, busy):
        state = "disabled" if busy else "normal"
        try:
            self.extract_btn.config(state=state)
            self.build_btn.config(state=state)
        except Exception:
            pass

    def _finish_success(self):
        self.busy = False
        self._set_busy(False)
        self.status_var.set("Done")
        self.messagebox.showinfo("Done", "Finished successfully.")

    def _finish_error(self, text):
        self.busy = False
        self._set_busy(False)
        self.status_var.set("Error")
        self._append_log(text + "\n")
        self.messagebox.showerror("Error", text)
        self.log_queue = None
