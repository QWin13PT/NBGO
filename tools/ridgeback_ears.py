"""Ridgeback ear physics: build a Fox .sim (SimOnPhysics + PhObjectDesc) for the Ground Zeroes dog's ear bones from
D-Dog's fur sim (ddg0_main0_def_s00.sim), so every field keeps the game's own layout.

D-Dog's sim (read 2026-10-16): 13 kinematic root bodies (motionType 1, on animated bones) + 28 one-link fur bodies
(motionType 2), one PhBallsocketConstraint per fur body (bodyIndices = {child, parent} pairs over the rigid bodies;
PhObjectDesc.bodies alternates PhRigidBodyParam / PhPrimitiveShapeParam). Convention: the joint sits at the bone, the
body hangs along the rest direction refA (fur: 0.1 m straight down, SimAssociationUnit.bodyOffsetPos = that offset),
small capsule (type 5), limit in degrees, optional spring. Positions are in model space.

The GZ dog has two-link ears: SKL_400_HEADROOT -> SKL_610_LEAR01_SIM -> SKL_611_LEAR02_SIM (and 620 / 621 on the right).
We keep the SKL_006_HEAD root (SKL_400_HEADROOT sits at the same point and follows it) and D-Dog's four head fur
pieces (SKL_640..643, also on the head), renamed and relinked as base -> tip per ear; the 36 other bodies go.

Usage: python tools/ridgeback_ears.py <ddg0_main0_def_s00.sim> <gz dog0_main0_def.fmdl> <out.sim>
"""
from __future__ import annotations

import math
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fmdl_gz2tpp import gzs_hashes  # noqa: E402
from fmdl_tool import Fmdl  # noqa: E402
from fox2_edit import Fox2  # noqa: E402

EARS = (("SKL_610_LEAR01_SIM", "SKL_611_LEAR02_SIM"), ("SKL_620_REAR01_SIM", "SKL_621_REAR02_SIM"))
DONORS = ("SKL_640_LHIR_SIM", "SKL_641_RHIR_SIM", "SKL_642_THIR_SIM", "SKL_643_BHIR_SIM")   # D-Dog's head fur pieces
ROOT = "SKL_006_HEAD"
TIP_LEN = 0.05        # m past the last ear bone (the ear tip has no bone of its own)
LIMIT_DEG = 25.0      # how far each ear piece may swing from its rest direction
SPRING = 0.5          # pull back to the rest shape (D-Dog's throat fur uses 1, its head fur 0)
MASS = 0.05


def addr_of(e) -> int:
    return struct.unpack_from("<I", e.head, 0x0A)[0]


def build(src_sim: str, gz_model: str, out: str) -> None:
    f = Fox2(src_sim)
    P = f.prop
    by_addr = {addr_of(e): e for e in f.entities}
    cls = lambda e: f.names.get(e.class_hash, "")
    ptr = lambda e, n: struct.unpack_from("<Q", P(e, n).values, 0)[0]
    so = f.find("SimOnPhysics")
    ph = f.find("PhObjectDesc")
    bodies = [struct.unpack_from("<Q", P(ph, "bodies").values, i * 8)[0] for i in range(P(ph, "bodies").count)]
    rigid = bodies[0::2]
    shape_of = dict(zip(bodies[0::2], bodies[1::2]))
    if any(cls(by_addr[b]) != "PhRigidBodyParam" for b in rigid):
        raise SystemExit("PhObjectDesc.bodies is not rigid/shape pairs")
    cons = [struct.unpack_from("<Q", P(ph, "constraints").values, i * 8)[0] for i in range(P(ph, "constraints").count)]
    pairs = struct.unpack_from("<%di" % P(ph, "bodyIndices").count, P(ph, "bodyIndices").values)
    cons_of_child = {rigid[pairs[2 * k]]: cons[k] for k in range(len(cons))}
    assoc = {}   # bone name -> (assoc unit, its param, rigid body address)
    for e in f.entities:
        if cls(e) == "SimAssociationUnit":
            par = by_addr[ptr(e, "param")]
            name = f.names[struct.unpack_from("<Q", P(par, "boneName").values, 0)[0]]
            assoc[name] = (e, par, struct.unpack_from("<Q", P(e, "body").values, 24)[0])

    g = Fmdl(gz_model)
    world = {b["name"]: b["world"] for b in g.bones()}
    names = [ROOT] + [n for ear in EARS for n in ear]
    hashes = dict(zip(names, gzs_hashes(names, with_ext=False)))
    for n, h in hashes.items():
        f.add_string(n, h)

    def v3(x):
        return struct.pack("<4f", x[0], x[1], x[2], 0.0)

    def setv(e, n, raw):
        p = P(e, n)
        if len(raw) != len(p.values):
            raise SystemExit(f"{n}: size {len(raw)} != {len(p.values)}")
        p.values = raw

    keep_rigid = [assoc[ROOT][2]]
    new_sim = []    # (name, assoc unit)
    new_cons = []
    donor = iter(DONORS)
    for base, tip in EARS:
        a, b = world[base], world[tip]
        d = [b[i] - a[i] for i in range(3)]
        ln = math.sqrt(sum(x * x for x in d))
        u = [x / ln for x in d]
        for name, joint, length in ((base, a, ln), (tip, b, TIP_LEN)):
            unit, par, body = assoc[next(donor)]
            setv(par, "boneName", struct.pack("<QQ", hashes[name], 0))
            off = [u[i] * length * 0.5 for i in range(3)]
            setv(unit, "bodyOffsetPos", v3(off))
            rb = by_addr[body]
            setv(rb, "defaultPosition", v3([joint[i] + off[i] for i in range(3)]))
            setv(rb, "mass", struct.pack("<f", MASS) + P(rb, "mass").values[4:])
            sh = by_addr[shape_of[body]]
            setv(sh, "size", v3((0.01, max(0.01, length * 0.25), 0.01)))
            c = by_addr[cons_of_child[body]]
            setv(c, "defaultPosition", v3(joint))
            setv(c, "refA", v3(u))
            setv(c, "refB", v3(u))
            setv(c, "limit", struct.pack("<f", LIMIT_DEG) + P(c, "limit").values[4:])
            setv(c, "springFlag", b"\x01" + P(c, "springFlag").values[1:])
            setv(c, "springConstant", struct.pack("<f", SPRING) + P(c, "springConstant").values[4:])
            keep_rigid.append(body)
            new_sim.append((name, unit))
            new_cons.append(addr_of(c))

    # lists: roots / sim bones (StringMap {u64 name hash, u64 address}), wind bones, bodies, constraints, pairs
    root_unit = assoc[ROOT][0]
    P(so, "simRootBones").count = 1
    P(so, "simRootBones").values = struct.pack("<QQ", hashes[ROOT], addr_of(root_unit))
    P(so, "simBones").count = len(new_sim)
    P(so, "simBones").values = b"".join(struct.pack("<QQ", hashes[n], addr_of(u)) for n, u in new_sim)
    f.set_array(f.find("SimWindControl"), "bones", [struct.pack("<Q", hashes[n]) for n, _ in new_sim])
    f.set_array(ph, "bodies", [struct.pack("<Q", x) for b in keep_rigid for x in (b, shape_of[b])])
    f.set_array(ph, "constraints", [struct.pack("<Q", c) for c in new_cons])
    f.set_array(ph, "bodyIndices", [struct.pack("<i", i) for i in (1, 0, 2, 1, 3, 0, 4, 3)])   # {child, parent}

    # drop every entity nothing kept points at (walk EntityPtr / EntityLink values from the DataSet)
    keep, todo = set(), [addr_of(f.find("DataSet"))]
    while todo:
        a = todo.pop()
        if a in keep or a not in by_addr:
            continue
        keep.add(a)
        for p in by_addr[a].props:
            if p.type in (13, 22):
                step = 8 if p.type == 13 and p.cont in (1, 3) else 16 if p.type == 13 else 32
                at = 8 if p.type == 13 and p.cont == 2 else 24 if p.type == 22 else 0
                for i in range(p.count):
                    todo.append(struct.unpack_from("<Q", p.values, i * step + at)[0])
    before = len(f.entities)
    f.entities = [e for e in f.entities if addr_of(e) in keep]
    f.save(out)
    if Fox2(out).pack() != open(out, "rb").read():
        raise SystemExit("sim does not round-trip")
    print(f"ear sim: {out} - {len(f.entities)} of {before} entities, roots [{ROOT}], "
          f"sim bones {[n for n, _ in new_sim]}, limit {LIMIT_DEG} deg, spring {SPRING}")


if __name__ == "__main__":
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    build(*sys.argv[1:4])
