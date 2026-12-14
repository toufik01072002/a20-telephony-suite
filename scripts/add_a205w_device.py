#!/usr/bin/env python3
import pathlib
import re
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

ipc_txt = ipc_c.read_text()
m = re.search(r"int\s+ipc_device_detect\s*\([^)]*\)\s*\{", ipc_txt)
if not m:
    print("ERREUR: ipc_device_detect introuvable dans ipc.c")
    sys.exit(1)

inject = """
\tfor (unsigned int i = 0; i < ipc_devices_count; i++) {
\t\tif (strcmp(ipc_devices[i].name, "a205w") == 0)
\t\t\treturn (int)i;
\t}
"""
if "a205w" not in ipc_txt:
    ipc_txt = ipc_txt[:m.end()] + inject + ipc_txt[m.end():]
    ipc_c.write_text(ipc_txt)
    print("[OK] ipc_device_detect retourne directement a205w")
