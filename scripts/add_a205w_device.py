#!/usr/bin/env python3
import pathlib
import sys

ipc_dir = pathlib.Path("libsamsung-ipc/samsung-ipc")
dev_c = ipc_dir / "ipc_devices.c"
ipc_c = ipc_dir / "ipc.c"

txt = dev_c.read_text()

# Repère la structure d'un appareil Exynos moderne (herolte) pour reprendre les ops noyau umts_ipc0/umts_rfs0
if '"a205w"' not in txt:
    anchor = '.name = "herolte",'
    pos = txt.find(anchor)
    if pos == -1:
        print("ERREUR: herolte introuvable dans ipc_devices.c")
        sys.exit(1)
    brace = txt.rfind("{", 0, pos)
    a205w_block = """\t{
\t\t.name = "a205w",
\t\t.board_name = "Samsung A20 CAN SINGLE 05 - Eureka Exynos7885 R9.0",
\t\t.kernel_version = NULL,
\t\t.fmt_ops = &herolte_fmt_ops,
\t\t.rfs_ops = &herolte_rfs_ops,
\t\t.handlers = &herolte_handlers,
\t\t.gprs_specs = &herolte_gprs_specs,
\t\t.nv_data_specs = &herolte_nv_data_specs,
\t},
"""
    txt = txt[:brace] + a205w_block + txt[brace:]
    dev_c.write_text(txt)
    print("[OK] Descripteur a205w ajoute dans ipc_devices.c")

# Si /proc/cpuinfo n'a pas de champ Hardware (cas du noyau Exynos7884B Eureka), selectionne a205w
ipc_txt = ipc_c.read_text()
detect_fail = "if (device < 0) {"
fallback = """if (device < 0) {
\t\tfor (unsigned int i = 0; i < ipc_devices_count; i++) {
\t\t\tif (strcmp(ipc_devices[i].name, "a205w") == 0) {
\t\t\t\tdevice = i;
\t\t\t\tbreak;
\t\t\t}
\t\t}
\t}
\tif (device < 0) {"""

if "a205w" not in ipc_txt and detect_fail in ipc_txt:
    ipc_txt = ipc_txt.replace(detect_fail, fallback, 1)
    ipc_c.write_text(ipc_txt)
    print("[OK] Fallback detection a205w active dans ipc.c")
