// Answer questions about the analysed mgsvtpp.exe and write a plain-text report. Run by tools/ghidra_query.py
// (Ghidra headless, -readOnly: nothing is saved back to the project). One query per line in the queries file:
//
//   strre <regex>         defined strings matching a Java regex, with their reference counts
//   str <text>            every exact NUL-terminated copy of <text>, who references it (code: function + instruction;
//                         data: the 8-byte words around the reference, e.g. a Lua {name, function} table)
//   strd <text>           same, then decompile every function that references it
//   bytes <hex ?? ..>     byte pattern hits (?? = any byte) with the instructions round them
//   bytesd <hex ?? ..>    same, then decompile the functions containing the hits
//   decomp <addr|name>    decompile the function containing <addr> (hex VA, 0x.., or rva:..) or named <name>
//   callers <addr|name>   who calls / references a function
//   callees <addr|name>   what a function calls
//   xrefs <addr>          every reference to an address
//   xrefsd <addr>         same, then decompile the functions that hold those references
//   ptrs <addr>           raw search for 8-byte pointers to an address (finds tables Ghidra did not type)
//   qwords <addr> [n]     n 8-byte words from <addr>, each described (function, string, small int pair)
//   disasm <addr> [n]     n instructions from <addr>
//   maxlines <n>          cap on decompiled lines per function (default 1500)
//   maxfuncs <n>          cap on functions decompiled per strd / bytesd (default 12)
//@category MGSVCS

import java.io.FileOutputStream;
import java.io.OutputStreamWriter;
import java.io.PrintWriter;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;
import java.util.regex.Pattern;

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileOptions;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.data.StringDataInstance;
import ghidra.program.model.listing.Data;
import ghidra.program.model.listing.DataIterator;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.Instruction;
import ghidra.program.model.mem.Memory;
import ghidra.program.model.mem.MemoryBlock;
import ghidra.program.model.symbol.Reference;
import ghidra.program.model.symbol.ReferenceIterator;

public class MgsvQuery extends GhidraScript {

    private PrintWriter out;
    private DecompInterface ifc;
    private List<Data> stringCache;
    private final Set<Address> decompiled = new HashSet<>();
    private int maxDecompLines = 1500;
    private int maxFuncs = 12;
    private static final int MAX_REFS = 60;

    @Override
    protected void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 2) {
            printerr("usage: MgsvQuery.java <out.txt> <queries.txt>");
            return;
        }
        out = new PrintWriter(new OutputStreamWriter(new FileOutputStream(args[0]), StandardCharsets.UTF_8));
        try {
            out.println("# Ghidra query report (decompiled game code: keep in analysis/raw/, never commit)");
            out.println("program: " + currentProgram.getName() + "  sha256: " + currentProgram.getExecutableSHA256());
            out.println("image base: " + currentProgram.getImageBase() + "  functions: "
                + currentProgram.getFunctionManager().getFunctionCount());
            out.println("queries: " + args[1]);
            out.println();
            for (String raw : Files.readAllLines(Paths.get(args[1]), StandardCharsets.UTF_8)) {
                String line = raw.trim();
                if (line.isEmpty() || line.startsWith("#")) {
                    continue;
                }
                monitor.checkCancelled();
                String cmd = line.split("\\s+", 2)[0];
                String arg = line.substring(cmd.length()).trim();
                out.println("=".repeat(110));
                out.println(">> " + line);
                println("query: " + line);
                try {
                    dispatch(cmd, arg);
                }
                catch (Exception e) {
                    out.println("ERROR: " + e);
                }
                out.println();
                out.flush();
            }
        }
        finally {
            if (ifc != null) {
                ifc.dispose();
            }
            out.close();
        }
    }

    private void dispatch(String cmd, String arg) throws Exception {
        switch (cmd) {
            case "strre": cmdStrRe(arg); break;
            case "str": cmdStr(arg, false); break;
            case "strd": cmdStr(arg, true); break;
            case "bytes": cmdBytes(arg, false); break;
            case "bytesd": cmdBytes(arg, true); break;
            case "decomp": for (Function f : functionsFor(arg)) decompile(f); break;
            case "callers": cmdCallers(arg); break;
            case "callees": cmdCallees(arg); break;
            case "xrefs": reportRefsTo(parseAddr(arg), new LinkedHashSet<>()); break;
            case "xrefsd": {
                Set<Function> users = new LinkedHashSet<>();
                reportRefsTo(parseAddr(arg), users);
                decompileAll(users);
                break;
            }
            case "ptrs": cmdPtrs(parseAddr(arg)); break;
            case "qwords": cmdQwords(arg); break;
            case "disasm": cmdDisasm(arg); break;
            case "maxlines": maxDecompLines = Integer.parseInt(arg); out.println("ok"); break;
            case "maxfuncs": maxFuncs = Integer.parseInt(arg); out.println("ok"); break;
            default: out.println("unknown command '" + cmd + "'");
        }
    }

    // ---- addresses and names

    private long imageBase() {
        return currentProgram.getImageBase().getOffset();
    }

    private Address parseAddr(String s) {
        s = s.trim().split("\\s+")[0];
        if (s.startsWith("rva:")) {
            return toAddr(imageBase() + Long.parseLong(strip0x(s.substring(4)), 16));
        }
        return toAddr(Long.parseUnsignedLong(strip0x(s), 16));
    }

    private static String strip0x(String s) {
        return s.startsWith("0x") || s.startsWith("0X") ? s.substring(2) : s;
    }

    private List<Function> functionsFor(String arg) {
        List<Function> fs = new ArrayList<>();
        try {
            Address a = parseAddr(arg);
            Function f = getFunctionContaining(a);
            if (f == null && getInstructionAt(a) == null) {
                disassemble(a);   // code reached only through a vtable: analysis never marked it
            }
            if (f == null && getInstructionAt(a) != null) {
                f = createFunction(a, null);   // this run only: the wrapper opens the project -readOnly
                if (f != null) {
                    out.println("(created a function at " + a + " for this query; not saved)");
                }
            }
            if (f != null) {
                fs.add(f);
            }
            else {
                out.println("no function contains " + a);
            }
        }
        catch (NumberFormatException e) {
            fs.addAll(getGlobalFunctions(arg.trim()));
            if (fs.isEmpty()) {
                out.println("no function named " + arg);
            }
        }
        return fs;
    }

    private String fname(Function f) {
        if (f == null) {
            return "(no function)";
        }
        return String.format("%s @ %s (rva %x)", f.getName(), f.getEntryPoint(), f.getEntryPoint().getOffset() - imageBase());
    }

    private static String esc(String s) {
        String t = s.replace("\\", "\\\\").replace("\n", "\\n").replace("\r", "\\r").replace("\t", "\\t");
        return t.length() > 200 ? t.substring(0, 200) + "..." : t;
    }

    // ---- strings

    private List<Data> strings() {
        if (stringCache == null) {
            stringCache = new ArrayList<>();
            DataIterator it = currentProgram.getListing().getDefinedData(true);
            while (it.hasNext()) {
                Data d = it.next();
                if (d.hasStringValue()) {
                    stringCache.add(d);
                }
            }
            out.println("(" + stringCache.size() + " defined strings)");
        }
        return stringCache;
    }

    private static String strVal(Data d) {
        String s = StringDataInstance.getStringDataInstance(d).getStringValue();
        return s == null ? "" : s;
    }

    private String readCString(Address a, int max) {
        StringBuilder sb = new StringBuilder();
        try {
            for (int i = 0; i < max; i++) {
                byte b = currentProgram.getMemory().getByte(a.add(i));
                if (b == 0) {
                    return sb.length() >= 3 ? sb.toString() : null;
                }
                if (b < 0x20 || b > 0x7e) {
                    return null;
                }
                sb.append((char) b);
            }
        }
        catch (Exception e) {
            return null;
        }
        return null;
    }

    private void cmdStrRe(String re) {
        Pattern p = Pattern.compile(re);
        int n = 0;
        for (Data d : strings()) {
            String s = strVal(d);
            if (p.matcher(s).find()) {
                int refs = currentProgram.getReferenceManager().getReferenceCountTo(d.getAddress());
                out.printf("%s  refs=%d  \"%s\"%n", d.getAddress(), refs, esc(s));
                if (++n >= 300) {
                    out.println("... (capped at 300)");
                    break;
                }
            }
        }
        if (n == 0) {
            out.println("no defined string matches (try str <exact text>: it searches raw memory)");
        }
    }

    private List<Address> findExactString(String lit) throws Exception {
        byte[] body = lit.getBytes(StandardCharsets.US_ASCII);
        byte[] pat = Arrays.copyOf(body, body.length + 1);
        Memory mem = currentProgram.getMemory();
        List<Address> hits = new ArrayList<>();
        for (MemoryBlock b : mem.getBlocks()) {
            if (!b.isInitialized()) {
                continue;
            }
            Address a = b.getStart();
            while (hits.size() < 40) {
                Address h = mem.findBytes(a, b.getEnd(), pat, null, true, monitor);
                if (h == null) {
                    break;
                }
                boolean atStart = h.equals(b.getStart());
                if (!atStart) {
                    try {
                        atStart = mem.getByte(h.subtract(1)) == 0;
                    }
                    catch (Exception e) {
                        atStart = true;
                    }
                }
                if (atStart) {
                    hits.add(h);
                }
                if (h.compareTo(b.getEnd()) >= 0) {
                    break;
                }
                a = h.add(1);
            }
        }
        return hits;
    }

    private void cmdStr(String lit, boolean doDecomp) throws Exception {
        Set<Function> users = new LinkedHashSet<>();
        List<Address> hits = findExactString(lit);
        if (hits.isEmpty()) {
            out.println("not found");
        }
        for (Address h : hits) {
            MemoryBlock b = currentProgram.getMemory().getBlock(h);
            out.printf("\"%s\" at %s (rva %x, %s)%n", esc(lit), h, h.getOffset() - imageBase(), b == null ? "?" : b.getName());
            reportRefsTo(h, users);
        }
        if (doDecomp) {
            decompileAll(users);
        }
    }

    // ---- references

    private void reportRefsTo(Address target, Set<Function> users) throws Exception {
        ReferenceIterator it = currentProgram.getReferenceManager().getReferencesTo(target);
        int n = 0;
        while (it.hasNext()) {
            Reference r = it.next();
            if (++n > MAX_REFS) {
                out.println("    ... more references (capped)");
                break;
            }
            Address from = r.getFromAddress();
            Instruction ins = getInstructionAt(from);
            if (ins != null) {
                Function f = getFunctionContaining(from);
                out.printf("    code %s  %-48s in %s%n", from, ins, fname(f));
                if (f != null) {
                    users.add(f);
                }
            }
            else {
                out.printf("    data %s (%s)%n", from, r.getReferenceType());
                dumpWords(from, -3, 5);
            }
        }
        if (n == 0) {
            List<Address> ps = findPointers(target);
            out.println("    no Ghidra references; raw 8-byte pointers: " + ps.size());
            for (Address p : ps) {
                out.printf("    ptr at %s%n", p);
                dumpWords(p, -3, 5);
            }
        }
    }

    private List<Address> findPointers(Address target) throws Exception {
        long v = target.getOffset();
        byte[] pat = new byte[8];
        for (int i = 0; i < 8; i++) {
            pat[i] = (byte) (v >>> (8 * i));
        }
        Memory mem = currentProgram.getMemory();
        List<Address> hits = new ArrayList<>();
        for (MemoryBlock b : mem.getBlocks()) {
            if (!b.isInitialized()) {
                continue;
            }
            Address a = b.getStart();
            while (hits.size() < 30) {
                Address h = mem.findBytes(a, b.getEnd(), pat, null, true, monitor);
                if (h == null) {
                    break;
                }
                hits.add(h);
                if (h.compareTo(b.getEnd()) >= 0) {
                    break;
                }
                a = h.add(1);
            }
        }
        return hits;
    }

    private void cmdPtrs(Address target) throws Exception {
        List<Address> ps = findPointers(target);
        out.println("raw 8-byte pointers to " + target + ": " + ps.size());
        for (Address p : ps) {
            Function f = getFunctionContaining(p);
            out.printf("  ptr at %s %s%n", p, f == null ? "" : "in " + fname(f));
            dumpWords(p, -3, 5);
        }
    }

    private void cmdCallers(String arg) {
        for (Function f : functionsFor(arg)) {
            out.println("callers / references of " + fname(f));
            ReferenceIterator it = currentProgram.getReferenceManager().getReferencesTo(f.getEntryPoint());
            int n = 0;
            while (it.hasNext() && n++ < 300) {
                Reference r = it.next();
                out.printf("    %s %-16s in %s%n", r.getFromAddress(), r.getReferenceType(),
                    fname(getFunctionContaining(r.getFromAddress())));
            }
        }
    }

    private void cmdCallees(String arg) throws Exception {
        for (Function f : functionsFor(arg)) {
            out.println("callees of " + fname(f));
            for (Function c : f.getCalledFunctions(monitor)) {
                out.println("    " + fname(c));
            }
        }
    }

    // ---- memory views

    private String describe(long v) {
        Address a;
        try {
            a = toAddr(v);
        }
        catch (Exception e) {
            return "";
        }
        if (a == null || !currentProgram.getMemory().contains(a)) {
            long lo = v & 0xffffffffL, hi = v >>> 32;
            return String.format("(u32 %d, %d)", lo, hi);
        }
        Function f = getFunctionAt(a);
        if (f != null) {
            return "FUNC " + f.getName();
        }
        Data d = getDataAt(a);
        if (d != null && d.hasStringValue()) {
            return "STR \"" + esc(strVal(d)) + "\"";
        }
        String s = readCString(a, 120);
        if (s != null) {
            return "str? \"" + esc(s) + "\"";
        }
        Function c = getFunctionContaining(a);
        if (c != null) {
            return "inside " + c.getName();
        }
        MemoryBlock b = currentProgram.getMemory().getBlock(a);
        return b == null ? "" : "-> " + b.getName();
    }

    private void dumpWords(Address at, int from, int to) {
        Memory mem = currentProgram.getMemory();
        for (int i = from; i <= to; i++) {
            try {
                Address a = at.add(8L * i);
                long v = mem.getLong(a);
                out.printf("        %s %s %016x  %s%n", i == 0 ? ">" : " ", a, v, describe(v));
            }
            catch (Exception e) {
                // outside memory: skip
            }
        }
    }

    private void cmdQwords(String arg) {
        String[] p = arg.split("\\s+");
        int n = p.length > 1 ? Integer.parseInt(p[1]) : 16;
        dumpWords(parseAddr(p[0]), 0, n - 1);
    }

    private void cmdDisasm(String arg) {
        String[] p = arg.split("\\s+");
        int n = p.length > 1 ? Integer.parseInt(p[1]) : 30;
        Instruction ins = getInstructionContaining(parseAddr(p[0]));
        if (ins == null) {
            out.println("no instruction at " + p[0]);
            return;
        }
        for (int i = 0; i < n && ins != null; i++, ins = ins.getNext()) {
            out.printf("    %s  %s%n", ins.getAddress(), ins);
        }
    }

    // ---- byte patterns

    private void cmdBytes(String pattern, boolean doDecomp) throws Exception {
        String[] tok = pattern.trim().split("\\s+");
        byte[] bytes = new byte[tok.length];
        byte[] mask = new byte[tok.length];
        for (int i = 0; i < tok.length; i++) {
            if (tok[i].equals("??")) {
                bytes[i] = 0;
                mask[i] = 0;
            }
            else {
                bytes[i] = (byte) Integer.parseInt(tok[i], 16);
                mask[i] = (byte) 0xff;
            }
        }
        Memory mem = currentProgram.getMemory();
        Set<Function> users = new LinkedHashSet<>();
        int n = 0;
        for (MemoryBlock b : mem.getBlocks()) {
            if (!b.isInitialized() || !b.isExecute()) {
                continue;
            }
            Address a = b.getStart();
            while (n < 20) {
                Address h = mem.findBytes(a, b.getEnd(), bytes, mask, true, monitor);
                if (h == null) {
                    break;
                }
                n++;
                Function f = getFunctionContaining(h);
                out.printf("hit %s (rva %x, %s) in %s%n", h, h.getOffset() - imageBase(), b.getName(), fname(f));
                if (f != null) {
                    users.add(f);
                }
                Instruction ins = getInstructionContaining(h);
                for (int k = 0; k < 4 && ins != null && ins.getPrevious() != null; k++) {
                    ins = ins.getPrevious();
                }
                for (int k = 0; k < 12 && ins != null; k++, ins = ins.getNext()) {
                    out.printf("    %s  %s%n", ins.getAddress(), ins);
                }
                if (h.compareTo(b.getEnd()) >= 0) {
                    break;
                }
                a = h.add(1);
            }
        }
        if (n == 0) {
            out.println("no hits in executable blocks");
        }
        if (doDecomp) {
            decompileAll(users);
        }
    }

    // ---- decompiler

    private DecompInterface decompiler() {
        if (ifc == null) {
            ifc = new DecompInterface();
            ifc.setOptions(new DecompileOptions());
            ifc.toggleCCode(true);
            ifc.toggleSyntaxTree(true);
            ifc.setSimplificationStyle("decompile");
            if (!ifc.openProgram(currentProgram)) {
                out.println("decompiler failed to open program: " + ifc.getLastMessage());
            }
        }
        return ifc;
    }

    private void decompileAll(Set<Function> fs) {
        int n = 0;
        for (Function f : fs) {
            if (n++ >= maxFuncs) {
                out.println("(" + (fs.size() - maxFuncs) + " more functions not decompiled; raise maxfuncs)");
                break;
            }
            decompile(f);
        }
    }

    private void decompile(Function f) {
        out.println("-".repeat(110));
        out.printf("FUNCTION %s  size %d bytes%n", fname(f), f.getBody().getNumAddresses());
        if (!decompiled.add(f.getEntryPoint())) {
            out.println("(already decompiled above)");
            return;
        }
        DecompileResults r = decompiler().decompileFunction(f, 180, monitor);
        if (r == null || !r.decompileCompleted() || r.getDecompiledFunction() == null) {
            out.println("decompile failed: " + (r == null ? "" : r.getErrorMessage()));
            return;
        }
        String[] ls = r.getDecompiledFunction().getC().split("\n");
        for (int i = 0; i < ls.length && i < maxDecompLines; i++) {
            out.println(ls[i]);
        }
        if (ls.length > maxDecompLines) {
            out.println("... (" + (ls.length - maxDecompLines) + " more lines; raise maxlines)");
        }
    }
}
