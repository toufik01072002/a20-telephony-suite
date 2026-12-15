#!/usr/bin/env python3
import json
import os
import socket
import tkinter as tk
from tkinter import ttk, messagebox

SOCK_PATH = "/run/telephony.sock"
STATE_PATH = "/run/telephony_state.json"
SMS_LOG_PATH = "/var/lib/telephony/sms_history.json"


def send_cmd(cmd: str):
    try:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(1.5)
        s.connect(SOCK_PATH)
        s.sendall((cmd + "\n").encode("utf-8"))
        s.close()
    except Exception as e:
        print(f"[UI] Erreur socket: {e}")


class TelephonyApp(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title("Galaxy A20 - Téléphonie")
        self.geometry("420x680")
        self.configure(bg="#121212")

        self.state_data = {
            "airplane": 0, "data_enabled": 0, "speaker": 0, "muted": 0,
            "signal": 0, "act": 0, "operator": "Djezzy", "call_state": "IDLE", "number": ""
        }

        self._build_status_bar()
        self._build_tabs()
        self.after(500, self._poll_state)

    def _build_status_bar(self):
        bar = tk.Frame(self, bg="#1E1E1E", pady=8, padx=10)
        bar.pack(fill="x")

        self.lbl_op = tk.Label(bar, text="Djezzy", fg="#FFFFFF", bg="#1E1E1E", font=("Sans", 11, "bold"))
        self.lbl_op.pack(side="left")

        self.lbl_sig = tk.Label(bar, text="Signal: --", fg="#4CAF50", bg="#1E1E1E", font=("Sans", 10))
        self.lbl_sig.pack(side="right")

    def _build_tabs(self):
        style = ttk.Style()
        style.theme_use("clam")
        style.configure("TNotebook", background="#121212", borderwidth=0)
        style.configure("TNotebook.Tab", background="#252525", foreground="#CCCCCC", padding=[12, 6])
        style.map("TNotebook.Tab", background=[("selected", "#E53935")], foreground=[("selected", "#FFFFFF")])

        nb = ttk.Notebook(self)
        nb.pack(fill="both", expand=True, padx=6, pady=6)

        self.tab_call = tk.Frame(nb, bg="#121212")
        self.tab_sms = tk.Frame(nb, bg="#121212")
        self.tab_net = tk.Frame(nb, bg="#121212")

        nb.add(self.tab_call, text="Appels")
        nb.add(self.tab_sms, text="SMS")
        nb.add(self.tab_net, text="Réseau & 4G")

        self._build_call_tab()
        self._build_sms_tab()
        self._build_net_tab()

    def _build_call_tab(self):
        self.lbl_call_banner = tk.Label(
            self.tab_call, text="Prêt", fg="#90CAF9", bg="#1A237E",
            font=("Sans", 11, "bold"), pady=8
        )
        self.lbl_call_banner.pack(fill="x", pady=(6, 10))

        self.num_var = tk.StringVar()
        entry = tk.Entry(
            self.tab_call, textvariable=self.num_var, font=("Sans", 20, "bold"),
            justify="center", bg="#1E1E1E", fg="#FFFFFF", insertbackground="#FFFFFF", relief="flat"
        )
        entry.pack(fill="x", padx=16, pady=8, ipady=8)

        pad = tk.Frame(self.tab_call, bg="#121212")
        pad.pack(pady=6)

        keys = [
            ["1", "2", "3"],
            ["4", "5", "6"],
            ["7", "8", "9"],
            ["*", "0", "#"]
        ]
        for r, row in enumerate(keys):
            for c, ch in enumerate(row):
                tk.Button(
                    pad, text=ch, width=5, height=2, font=("Sans", 14, "bold"),
                    bg="#262626", fg="#FFFFFF", activebackground="#424242", relief="flat",
                    command=lambda k=ch: self.num_var.set(self.num_var.get() + k)
                ).grid(row=r, column=c, padx=6, pady=6)

        row_extra = tk.Frame(self.tab_call, bg="#121212")
        row_extra.pack(pady=4)
        tk.Button(
            row_extra, text="+", width=6, bg="#262626", fg="#FFFFFF", relief="flat",
            command=lambda: self.num_var.set(self.num_var.get() + "+")
        ).pack(side="left", padx=6)
        tk.Button(
            row_extra, text="Effacer", width=8, bg="#37474F", fg="#FFFFFF", relief="flat",
            command=lambda: self.num_var.set(self.num_var.get()[:-1])
        ).pack(side="left", padx=6)

        ctrl = tk.Frame(self.tab_call, bg="#121212")
        ctrl.pack(pady=12)

        tk.Button(
            ctrl, text="APPELER / DÉCROCHER", bg="#2E7D32", fg="#FFFFFF",
            font=("Sans", 11, "bold"), padx=12, pady=10, relief="flat",
            command=self._on_call_or_answer
        ).grid(row=0, column=0, padx=6)

        tk.Button(
            ctrl, text="RACCROCHER", bg="#C62828", fg="#FFFFFF",
            font=("Sans", 11, "bold"), padx=12, pady=10, relief="flat",
            command=lambda: send_cmd("HANGUP")
        ).grid(row=0, column=1, padx=6)

        aud = tk.Frame(self.tab_call, bg="#121212")
        aud.pack(pady=6)

        self.btn_spk = tk.Button(
            aud, text="Haut-parleur: OFF", bg="#262626", fg="#FFFFFF",
            padx=10, pady=8, relief="flat", command=self._toggle_speaker
        )
        self.btn_spk.grid(row=0, column=0, padx=6)

        self.btn_mute = tk.Button(
            aud, text="Micro: ACTIF", bg="#262626", fg="#FFFFFF",
            padx=10, pady=8, relief="flat", command=self._toggle_mute
        )
        self.btn_mute.grid(row=0, column=1, padx=6)

    def _build_sms_tab(self):
        self.sms_box = tk.Text(
            self.tab_sms, bg="#1A1A1A", fg="#E0E0E0", font=("Sans", 10),
            state="disabled", wrap="word", relief="flat"
        )
        self.sms_box.pack(fill="both", expand=True, padx=8, pady=8)

        frm = tk.Frame(self.tab_sms, bg="#121212")
        frm.pack(fill="x", padx=8, pady=6)

        tk.Label(frm, text="Destinataire:", fg="#CCCCCC", bg="#121212").pack(anchor="w")
        self.sms_to = tk.Entry(frm, bg="#252525", fg="#FFFFFF", insertbackground="#FFFFFF", relief="flat")
        self.sms_to.pack(fill="x", pady=4, ipady=4)

        tk.Label(frm, text="Message:", fg="#CCCCCC", bg="#121212").pack(anchor="w")
        self.sms_msg = tk.Entry(frm, bg="#252525", fg="#FFFFFF", insertbackground="#FFFFFF", relief="flat")
        self.sms_msg.pack(fill="x", pady=4, ipady=6)

        tk.Button(
            frm, text="Envoyer SMS", bg="#1565C0", fg="#FFFFFF",
            font=("Sans", 10, "bold"), pady=8, relief="flat", command=self._on_send_sms
        ).pack(fill="x", pady=6)

    def _build_net_tab(self):
        frm = tk.Frame(self.tab_net, bg="#121212", padx=16, pady=20)
        frm.pack(fill="both", expand=True)

        self.btn_data = tk.Button(
            frm, text="Données Mobiles 4G (Djezzy): OFF", bg="#262626", fg="#FFFFFF",
            font=("Sans", 11, "bold"), pady=14, relief="flat", command=self._toggle_data
        )
        self.btn_data.pack(fill="x", pady=10)

        self.btn_ap = tk.Button(
            frm, text="Mode Avion: OFF", bg="#262626", fg="#FFFFFF",
            font=("Sans", 11, "bold"), pady=14, relief="flat", command=self._toggle_airplane
        )
        self.btn_ap.pack(fill="x", pady=10)

        tk.Button(
            frm, text="Forcer 3G (Appels Entrants/Sortants)", bg="#1565C0", fg="#FFFFFF",
            font=("Sans", 10, "bold"), pady=12, relief="flat", command=lambda: send_cmd("NETMODE 3G")
        ).pack(fill="x", pady=8)

        tk.Button(
            frm, text="Mode 4G LTE Auto", bg="#00695C", fg="#FFFFFF",
            font=("Sans", 10, "bold"), pady=12, relief="flat", command=lambda: send_cmd("NETMODE 4G")
        ).pack(fill="x", pady=8)

    def _on_call_or_answer(self):
        if self.state_data.get("call_state") == "INCOMING":
            send_cmd("ANSWER")
        else:
            num = self.num_var.get().strip()
            if num:
                send_cmd(f"DIAL {num}")

    def _toggle_speaker(self):
        nxt = 0 if self.state_data.get("speaker") else 1
        send_cmd(f"SPEAKER {nxt}")

    def _toggle_mute(self):
        nxt = 0 if self.state_data.get("muted") else 1
        send_cmd(f"MUTE {nxt}")

    def _toggle_data(self):
        nxt = 0 if self.state_data.get("data_enabled") else 1
        send_cmd(f"DATA {nxt}")

    def _toggle_airplane(self):
        nxt = 0 if self.state_data.get("airplane") else 1
        send_cmd(f"AIRPLANE {nxt}")

    def _on_send_sms(self):
        to = self.sms_to.get().strip()
        msg = self.sms_msg.get().strip()
        if not to or not msg:
            messagebox.showwarning("SMS", "Veuillez saisir un numéro et un message.")
            return
        send_cmd(f"SMS {to} {msg}")
        self.sms_msg.delete(0, "end")

    def _refresh_sms_history(self):
        if not os.path.exists(SMS_LOG_PATH):
            return
        try:
            with open(SMS_LOG_PATH, "r", encoding="utf-8") as f:
                lines = f.readlines()[-40:]
            self.sms_box.configure(state="normal")
            self.sms_box.delete("1.0", "end")
            for ln in lines:
                item = json.loads(ln)
                prefix = "→" if item.get("dir") == "OUT" else "←"
                self.sms_box.insert("end", f"{prefix} [{item.get('num')}] {item.get('text')}\n\n")
            self.sms_box.see("end")
            self.sms_box.configure(state="disabled")
        except Exception:
            pass

    def _poll_state(self):
        if os.path.exists(STATE_PATH):
            try:
                with open(STATE_PATH, "r", encoding="utf-8") as f:
                    self.state_data = json.load(f)
            except Exception:
                pass

        op = self.state_data.get("operator", "Djezzy")
        act_map = {1: "2G", 2: "EDGE", 3: "3G", 4: "H+", 7: "4G LTE", 33: "4G LTE", 33: "4G LTE", 33: "4G LTE"}
        net_txt = act_map.get(self.state_data.get("act", 0), "")
        self.lbl_op.configure(text=f"{op} {net_txt}".strip())
        self.lbl_sig.configure(text=f"Signal: {self.state_data.get('signal', 0)}/5")

        cs = self.state_data.get("call_state", "IDLE")
        num = self.state_data.get("number", "")
        if cs == "INCOMING":
            self.lbl_call_banner.configure(text=f"APPEL ENTRANT {num}", bg="#E65100", fg="#FFFFFF")
        elif cs == "DIALING":
            self.lbl_call_banner.configure(text=f"Numérotation {num}...", bg="#1565C0", fg="#FFFFFF")
        elif cs == "ACTIVE":
            self.lbl_call_banner.configure(text=f"EN COMMUNICATION {num}", bg="#2E7D32", fg="#FFFFFF")
        else:
            self.lbl_call_banner.configure(text="Prêt", bg="#1A237E", fg="#90CAF9")

        spk = self.state_data.get("speaker", 0)
        self.btn_spk.configure(text=f"Haut-parleur: {'ON' if spk else 'OFF'}", bg="#EF6C00" if spk else "#262626")

        mut = self.state_data.get("muted", 0)
        self.btn_mute.configure(text=f"Micro: {'COUPÉ' if mut else 'ACTIF'}", bg="#C62828" if mut else "#262626")

        dat = self.state_data.get("data_enabled", 0)
        self.btn_data.configure(text=f"Données Mobiles 4G (Djezzy): {'ON' if dat else 'OFF'}", bg="#2E7D32" if dat else "#262626")

        ap = self.state_data.get("airplane", 0)
        self.btn_ap.configure(text=f"Mode Avion: {'ON' if ap else 'OFF'}", bg="#AD1457" if ap else "#262626")

        self._refresh_sms_history()
        self.after(800, self._poll_state)


if __name__ == "__main__":
    app = TelephonyApp()
    app.mainloop()
