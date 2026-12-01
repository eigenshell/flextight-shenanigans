# SPDX-License-Identifier: GPL-2.0-or-later
import json
import os

from ghidra.app.util.demangler import DemanglerUtil

TARGETS = ["CScannerSCSI", "SCSIScan", "ASPI", "SendASPI32", "CDB",
           "Firmware", "CodeLoaded", "CalcCCDPos", "CatchBands"]

out = {}
fm = currentProgram.getFunctionManager()
for f in fm.getFunctions(True):
    sym = DemanglerUtil.demangle(currentProgram, f.getSymbol())
    name = str(sym) if sym else f.getName()
    for t in TARGETS:
        if t.lower() in name.lower():
            out.setdefault(t, []).append(
                {"name": name, "addr": hex(f.getEntryPoint().getOffset())})

payload = "RECON_JSON " + json.dumps(out)
print(payload)


def write_to_a_file_as_pyghidra_run_script_print_never_reaches_the_terminal(
        text):
    repo_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out_path = os.path.join(repo_root, "tools", "ghidra_out", "recon_json.txt")
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "w") as fh:
        fh.write(text + "\n")
    return out_path


print("RECON_WRITTEN " +
      write_to_a_file_as_pyghidra_run_script_print_never_reaches_the_terminal(
          payload))
