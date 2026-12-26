// Ghidra headless script: finds the "HUFF" and "JDLZ" magic strings in the current
// program and prints the decompiled C of every function that refers to them, to
// locate the texture decompressors (docs/formats/texture-tpk.md). Java because
// Ghidra's .py scripts need PyGhidra set up.
//
// Run via: analyzeHeadless <project dir> <project name> -process <program> \
//     -noanalysis -scriptPath tools/ghidra_scripts -postScript FindHuff.java

import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.program.model.listing.Data;
import ghidra.program.model.listing.DataIterator;
import ghidra.program.model.listing.Function;
import ghidra.program.model.address.Address;
import ghidra.program.model.symbol.Reference;
import ghidra.util.task.ConsoleTaskMonitor;

import java.util.HashSet;
import java.util.Set;

public class FindHuff extends GhidraScript {
    @Override
    public void run() throws Exception {
        println("=== Program: " + currentProgram.getName() + " ===");

        Set<Function> targetFuncs = new HashSet<>();

        DataIterator it = currentProgram.getListing().getDefinedData(true);
        while (it.hasNext()) {
            Data data = it.next();
            Object val;
            try {
                val = data.getValue();
            } catch (Exception e) {
                continue;
            }
            if (val == null) continue;
            String s = val.toString();
            if (s.contains("HUFF") || s.contains("JDLZ")) {
                Address addr = data.getAddress();
                println("STRING @ " + addr + " : " + s);
                for (Reference ref : getReferencesTo(addr)) {
                    Address fromAddr = ref.getFromAddress();
                    Function func = currentProgram.getFunctionManager().getFunctionContaining(fromAddr);
                    if (func != null) {
                        println("  referenced by function: " + func.getName() + " @ " + func.getEntryPoint());
                        targetFuncs.add(func);
                    }
                }
            }
        }

        if (targetFuncs.isEmpty()) {
            println("No functions found referencing HUFF/JDLZ strings directly.");
        }

        DecompInterface decomp = new DecompInterface();
        decomp.openProgram(currentProgram);
        ConsoleTaskMonitor monitor = new ConsoleTaskMonitor();

        for (Function func : targetFuncs) {
            println("\n\n##### DECOMPILE: " + func.getName() + " @ " + func.getEntryPoint() + " #####");
            DecompileResults res = decomp.decompileFunction(func, 60, monitor);
            if (res.decompileCompleted()) {
                println(res.getDecompiledFunction().getC());
            } else {
                println("decompile failed: " + res.getErrorMessage());
            }
        }
    }
}
