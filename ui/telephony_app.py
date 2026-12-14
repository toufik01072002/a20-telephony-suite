#!/usr/bin/env python3
import json, os, socket, tkinter as tk
from tkinter import ttk

SOCK_PATH = "/run/telephony.sock"
STATE_PATH = "/run/telephony_state.json"

def send_cmd(cmd):
    try:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.connect(SOCK_PATH)
        s.sendall((cmd + "\n").encode())
        s.close()
    except Exception as e:
        print("IPC err:", e)

root = tk.Tk()
root.title("Telephonie A20 - Djezzy")
root.geometry("380x620")
root.configure(bg="#1e1e2e")

top_var = tk.StringVar(value="Reseau: -- | Signal: --")
tk.Label(root, textvariable=top_var, font=("Sans", 11, "bold"),
         bg="#181825", fg="#a6e3a1", pady=8).pack(fill="x")

nb = ttk.Notebook(root)
nb.pack(fill="both", expand=True, padx=6, pady=6)

tab_call = tk.Frame(nb, bg="#1e1e2e")
tab_sms  = tk.Frame(nb, bg="#1e1e2e")
tab_net  = tk.Frame(nb, bg="#1e1e2e")
nb.add(tab_call, text="Appels")
nb.add(tab_sms,  text="SMS")
nb.add(tab_net,  text="Reseau / Avion")

num_var = tk.StringVar()
tk.Entry(tab_call, textvariable=num_var, font=("Sans", 20, "bold"),
         justify="center", bg="#313244", fg="#cdd6f4").pack(fill="x", padx=15, pady=12)

btn_row = tk.Frame(tab_call, bg="#1e1e2e")
btn_row.pack(pady=10)
tk.Button(btn_row, text="APPELER", bg="#40a02b", fg="white", width=9, height=2,
          command=lambda: send_cmd(f"CALL {num_var.get()}")).grid(row=0, column=0, padx=4)
tk.Button(btn_row, text="DECROCHER", bg="#1e66f5", fg="white", width=10, height=2,
          command=lambda: send_cmd("ANSWER")).grid(row=0, column=1, padx=4)
tk.Button(btn_row, text="RACCROCHER", bg="#d20f39", fg="white", width=10, height=2,
          command=lambda: send_cmd("HANGUP")).grid(row=0, column=2, padx=4)

tk.Button(tab_net, text="Activer Mode Avion", bg="#fab387", fg="#11111b", font=("Sans", 12, "bold"),
          command=lambda: send_cmd("AIRPLANE 1")).pack(fill="x", padx=20, pady=10)
tk.Button(tab_net, text="Desactiver Mode Avion", bg="#a6e3a1", fg="#11111b", font=("Sans", 12, "bold"),
          command=lambda: send_cmd("AIRPLANE 0")).pack(fill="x", padx=20, pady=6)
tk.Button(tab_net, text="Activer Donnees 4G", bg="#89b4fa", fg="#11111b", font=("Sans", 12, "bold"),
          command=lambda: send_cmd("DATA 1")).pack(fill="x", padx=20, pady=10)
tk.Button(tab_net, text="Couper Donnees 4G", bg="#f38ba8", fg="#11111b", font=("Sans", 12, "bold"),
          command=lambda: send_cmd("DATA 0")).pack(fill="x", padx=20, pady=6)

def refresh():
    if os.path.exists(STATE_PATH):
        try:
            st = json.load(open(STATE_PATH))
            mode = "AVION" if st.get("airplane") else f"{st.get('operator')} (ACT:{st.get('act')})"
            top_var.set(f"{mode} | Signal: {st.get('signal')}/5 | {st.get('call_state')}")
        except Exception:
            pass
    root.after(1000, refresh)

refresh()
root.mainloop()
