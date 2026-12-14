#!/usr/bin/env python3
import pathlib
import sys

ipc_root = pathlib.Path("/work/libsamsung-ipc/samsung-ipc")
ipc_c = ipc_root / "ipc.c"

# Selon la version de libsamsung-ipc, ipc_devices.c est soit directement
# dans samsung-ipc/, soit dans samsung-ipc/devices/.
candidates = list(ipc_root.rglob("ipc_devices.c"))
if not candidates:
    print(f"ERREUR: ipc_devices.c introuvable sous {ipc_root}")
    sys.exit(1)
if len(candidates) > 1:
    print("ERREUR: plusieurs ipc_devices.c trouvés: " + ", ".join(map(str, candidates)))
    sys.exit(1)

dev_c = candidates[0]
if not ipc_c.is_file():
    print(f"ERREUR: ipc.c introuvable: {ipc_c}")
    sys.exit(1)

txt = dev_c.read_text()

# Reprend provisoirement les opérations herolte; compatibilité matérielle A205W non démontrée.
if '"a205w"' not in txt:
    anchor = '.name = "herolte",'
    pos = txt.find(anchor)
    if pos == -1:
        print(f"ERREUR: herolte introuvable dans {dev_c}")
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
    print(f"[OK] Descripteur a205w ajouté dans {dev_c}")

# Fallback de détection si /proc/cpuinfo ne fournit pas le nom attendu.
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
    print("[OK] Fallback detection a205w activé dans ipc.c")
