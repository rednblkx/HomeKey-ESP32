# Parametric case for: Intellinet 561266 PoE extender + Olimex ESP32-POE-ISO + R503 + PN7161 (40x50 antenna)
# Runs inside Fusion 360 (globals: app, ui, design, adsk). All inputs in mm.
import adsk.core, adsk.fusion, json, math

# ------------------------------------------------------------------ inputs (mm)
SW_W, SW_D, SW_H = 140.0, 77.0, 28.0     # Intellinet 561266 datasheet: 77 x 140 x 28
OL_L, OL_W       = 98.0, 28.0            # Olimex ESP32-POE-ISO PCB
OL_STANDOFF, OL_H = 5.0, 17.0            # board lifted 5 mm, tallest part (RJ45) ~17 mm above standoff
AN_X, AN_Y       = 50.0, 40.0            # PN7161 flat antenna 40 x 50 (long side along X)
R503_HOLE        = 19.3                  # bore for the R503 (19 mm)
R503_BODY_D, R503_BODY_L = 25.0, 22.0    # keep-out behind the lid (assumed, check your module)
CL   = 1.0                               # clearance around parts
WALL, FLOOR, LID_T = 3.0, 3.0, 6.0
D_IN = SW_H + 8.0                        # inner depth
BEND = 30.0                              # room in front of the switch ports (they face the bottom wall) for cable bends
MB, MT = 9.0 + BEND, 2.0                 # bottom margin (screw posts + cable bend room), top margin
GLAND_D = 20.5                           # M20 cable gland bore (use 16.2 for M16, 18.6 for PG11)
GLAND_X = 22.0                           # glands at x = -22 / +22 (clear of the screw posts at x = +-45)
XIAO_L, XIAO_W = 21.0, 17.8              # OPTIONAL Seeed XIAO (Bluetooth proxy) footprint
XIAO_X = -45.0                           # centre of the optional XIAO bay in the head row (left of the sensor)
MARK_R_OUT, MARK_R_IN, MARK_DEPTH = 16.0, 14.0, 0.4   # NFC marker ring on the lid face
GAP  = 5.0
POST_R, PILOT_R, LIDHOLE_R = 4.0, 1.4, 1.7
EAR_W, EAR_L, EAR_T, EAR_HOLE_R = 18.0, 12.0, 5.0, 2.25
CORNER_R = 6.0
POCKET_X, POCKET_Y, POCKET_DEPTH = AN_X + 2.0, AN_Y + 2.0, 4.5   # leaves 1.5 mm skin in front of the antenna

# ------------------------------------------------------------------ derived layout
SW_BAY_W, SW_BAY_D = SW_W + 2*CL, SW_D + 2*CL
OL_BAY_L, OL_BAY_W = OL_L + 2*CL, OL_W + 2*CL
STRIP_H = 40.0
HEAD_H  = POCKET_Y + 4.0
WI = SW_BAY_W + 2*2.0
HI = MB + SW_BAY_D + GAP + STRIP_H + GAP + HEAD_H + MT
WO, HO = WI + 2*WALL, HI + 2*WALL
HT = FLOOR + D_IN
y0 = -HI/2
y_sw0 = y0 + MB;            y_sw1 = y_sw0 + SW_BAY_D
y_ol0 = y_sw1 + GAP;        y_ol1 = y_ol0 + OL_BAY_W
y_hd0 = y_ol0 + STRIP_H + GAP; y_hd1 = y_hd0 + HEAD_H
y_head = (y_hd0 + y_hd1)/2
x_r503 = 0.0                 # fingerprint bore centred
x_nfc  = 39.0                # right of the sensor: keeps 0.5 mm to the R503 body, clear of the lid screw
x_ol0  = -WI/2 + 22.0       # plug room on the left, Olimex RJ45 end faces left
posts = [(-45.0, y0 + 4.5), (45.0, y0 + 4.5), (-(WI/2 - 4.5), HI/2 - 4.5), (WI/2 - 4.5, HI/2 - 4.5)]

# ------------------------------------------------------------------ helpers
VI = adsk.core.ValueInput
FO = adsk.fusion.FeatureOperations
def cm(x): return x / 10.0
def P(x, y, z=0.0): return adsk.core.Point3D.create(cm(x), cm(y), cm(z))
root = design.rootComponent

def new_comp(name):
    occ = root.occurrences.addNewComponent(adsk.core.Matrix3D.create())
    occ.component.name = name
    return occ, occ.component

def rect_sk(comp, x0, y0_, x1, y1):
    sk = comp.sketches.add(comp.xYConstructionPlane)
    sk.sketchCurves.sketchLines.addTwoPointRectangle(P(x0, y0_), P(x1, y1))
    return sk

def circ_sk(comp, pts, r):
    sk = comp.sketches.add(comp.xYConstructionPlane)
    for (x, y) in pts:
        sk.sketchCurves.sketchCircles.addByCenterRadius(P(x, y), cm(r))
    return sk

def ext(comp, sk, z0, dist, op, name=None):
    coll = adsk.core.ObjectCollection.create()
    for i in range(sk.profiles.count):
        coll.add(sk.profiles.item(i))
    inp = comp.features.extrudeFeatures.createInput(coll, op)
    inp.startExtent = adsk.fusion.OffsetStartDefinition.create(VI.createByReal(cm(z0)))
    inp.setDistanceExtent(False, VI.createByReal(cm(dist)))
    f = comp.features.extrudeFeatures.add(inp)
    if name: f.name = name
    return f

def fillet_vertical(comp, body, r):
    edges = adsk.core.ObjectCollection.create()
    for e in body.edges:
        g = e.geometry
        if g.curveType == adsk.core.Curve3DTypes.Line3DCurveType:
            d = g.startPoint.vectorTo(g.endPoint)
            if abs(d.x) < 1e-6 and abs(d.y) < 1e-6:
                edges.add(e)
    fi = comp.features.filletFeatures.createInput()
    fi.addConstantRadiusEdgeSet(edges, VI.createByReal(cm(r)), True)
    comp.features.filletFeatures.add(fi)

def side_hole(comp, x_wall, y, z, r, name):
    """Round hole through a side wall (normal = X)."""
    pi = comp.constructionPlanes.createInput()
    pi.setByOffset(comp.yZConstructionPlane, VI.createByReal(cm(x_wall)))
    pl = comp.constructionPlanes.add(pi)
    if abs(pl.geometry.origin.x - cm(x_wall)) > 1e-4:   # offset direction was the other way
        pl.deleteMe()
        pi = comp.constructionPlanes.createInput()
        pi.setByOffset(comp.yZConstructionPlane, VI.createByReal(-cm(x_wall)))
        pl = comp.constructionPlanes.add(pi)
    assert abs(pl.geometry.origin.x - cm(x_wall)) < 1e-4, "could not place wall plane"
    sk = comp.sketches.add(pl)
    c = sk.modelToSketchSpace(adsk.core.Point3D.create(cm(x_wall), cm(y), cm(z)))
    sk.sketchCurves.sketchCircles.addByCenterRadius(adsk.core.Point3D.create(c.x, c.y, 0), cm(r))
    inp = comp.features.extrudeFeatures.createInput(sk.profiles.item(0), FO.CutFeatureOperation)
    inp.setSymmetricExtent(VI.createByReal(cm(12.0)), True)
    f = comp.features.extrudeFeatures.add(inp)
    f.name = name

# ------------------------------------------------------------------ clean up earlier runs of this script
for occ in list(root.occurrences):
    if occ.component.name.startswith("Gehaeuse_v2") or occ.component.name.startswith("Platzhalter_v2"):
        occ.deleteMe()
for occ in root.occurrences:
    if occ.component.name in ("Gehaeuse_Unterteil", "Deckel_Front"):
        occ.isLightBulbOn = False              # hide Gemini's first draft, nothing is deleted

# ------------------------------------------------------------------ tray
tray_occ, tray = new_comp("Gehaeuse_v2_Unterteil")
ext(tray, rect_sk(tray, -WO/2, -HO/2, WO/2, HO/2), 0, HT, FO.NewBodyFeatureOperation, "Aussenkoerper")
body = tray.bRepBodies.item(0)
body.name = "Unterteil_v2"
fillet_vertical(tray, body, CORNER_R)
ext(tray, rect_sk(tray, -WI/2, -HI/2, WI/2, HI/2), FLOOR, HT, FO.CutFeatureOperation, "Innenraum")
ext(tray, circ_sk(tray, posts, POST_R), FLOOR - 1.0, HT - FLOOR + 1.0, FO.JoinFeatureOperation, "Schraubdome")
ext(tray, circ_sk(tray, posts, PILOT_R), HT - 14.0, 15.0, FO.CutFeatureOperation, "Pilotloecher")

# wall ears (4x) with screw holes
ear_y = HO/2 - 30.0
ears = []
for sx in (-1, 1):
    for sy in (-1, 1):
        x_a, x_b = sorted((sx*(WO/2 - 1.0), sx*(WO/2 + EAR_L)))
        ears.append((x_a, sy*ear_y - EAR_W/2, x_b, sy*ear_y + EAR_W/2))
sk = tray.sketches.add(tray.xYConstructionPlane)
for (a, b, c, d) in ears:
    sk.sketchCurves.sketchLines.addTwoPointRectangle(P(a, b), P(c, d))
ext(tray, sk, 0, EAR_T, FO.JoinFeatureOperation, "Wandlaschen")
ear_holes = [(sx*(WO/2 + EAR_L/2 + 0.5), sy*ear_y) for sx in (-1, 1) for sy in (-1, 1)]
ext(tray, circ_sk(tray, ear_holes, EAR_HOLE_R), -1.0, EAR_T + 2.0, FO.CutFeatureOperation, "Laschenloecher")

# stops that keep the parts in place
sk = tray.sketches.add(tray.xYConstructionPlane)
for sx in (-1, 1):                                    # switch: stops on its strip-side edge
    xc = sx*55.0
    sk.sketchCurves.sketchLines.addTwoPointRectangle(P(xc - 4, y_sw1), P(xc + 4, y_sw1 + 3))
ol_x0, ol_x1 = x_ol0 - CL, x_ol0 + OL_L + CL
for (xa, ya) in ((ol_x0 - 3, y_ol0 - 3), (ol_x1, y_ol0 - 3), (ol_x0 - 3, y_ol1), (ol_x1, y_ol1)):   # Olimex: corner posts
    sk.sketchCurves.sketchLines.addTwoPointRectangle(P(xa, ya), P(xa + 3, ya + 3))
ext(tray, sk, FLOOR - 1.0, 9.0, FO.JoinFeatureOperation, "Anschlaege")

# cable glands: two M20 holes in the bottom wall, in front of the switch ports (in from outside, out to the Dahua).
# The switch-to-ESP patch cable stays inside. No LAN hole on the right and no door-opener hole any more.
z_cable = FLOOR + 14.0
def front_hole(comp, y_wall, x, z, r, name):
    """Round hole through the bottom wall (normal = Y)."""
    for sign in (1, -1):
        pi = comp.constructionPlanes.createInput()
        pi.setByOffset(comp.xZConstructionPlane, VI.createByReal(sign*cm(y_wall)))
        pl = comp.constructionPlanes.add(pi)
        if abs(pl.geometry.origin.y - cm(y_wall)) < 1e-4:
            break
        pl.deleteMe()
    assert abs(pl.geometry.origin.y - cm(y_wall)) < 1e-4, "could not place front wall plane"
    sk = comp.sketches.add(pl)
    c = sk.modelToSketchSpace(adsk.core.Point3D.create(cm(x), cm(y_wall), cm(z)))
    sk.sketchCurves.sketchCircles.addByCenterRadius(adsk.core.Point3D.create(c.x, c.y, 0), cm(r))
    inp = comp.features.extrudeFeatures.createInput(sk.profiles.item(0), FO.CutFeatureOperation)
    inp.setSymmetricExtent(VI.createByReal(cm(12.0)), True)
    comp.features.extrudeFeatures.add(inp).name = name
for i, gx in enumerate((-GLAND_X, GLAND_X)):
    front_hole(tray, -HO/2 + WALL/2, gx, z_cable, GLAND_D/2, "Kabelverschraubung_%d" % (i + 1))

# OPTIONAL bay for a Seeed XIAO ESP32-C3 Bluetooth proxy (not required): two rails and four corner stops, left of the sensor.
sk = tray.sketches.add(tray.xYConstructionPlane)
bx0, bx1 = XIAO_X - XIAO_L/2 - CL, XIAO_X + XIAO_L/2 + CL
by0, by1 = y_head - XIAO_W/2 - CL, y_head + XIAO_W/2 + CL
for (xa, ya) in ((bx0 - 2.5, by0 - 2.5), (bx1, by0 - 2.5), (bx0 - 2.5, by1), (bx1, by1)):
    sk.sketchCurves.sketchLines.addTwoPointRectangle(P(xa, ya), P(xa + 2.5, ya + 2.5))
ext(tray, sk, FLOOR - 1.0, 7.0, FO.JoinFeatureOperation, "XIAO_Anschlaege_optional")
sk = tray.sketches.add(tray.xYConstructionPlane)
for ya in (by0 + 2.0, by1 - 4.0):
    sk.sketchCurves.sketchLines.addTwoPointRectangle(P(bx0, ya), P(bx1, ya + 2.0))
ext(tray, sk, FLOOR - 1.0, 3.0, FO.JoinFeatureOperation, "XIAO_Auflage_optional")

# ------------------------------------------------------------------ lid (built directly at z = HT, closed position)
lid_occ, lid = new_comp("Gehaeuse_v2_Deckel")
ext(lid, rect_sk(lid, -WO/2, -HO/2, WO/2, HO/2), HT, LID_T, FO.NewBodyFeatureOperation, "Platte")
lbody = lid.bRepBodies.item(0)
lbody.name = "Deckel_v2"
fillet_vertical(lid, lbody, CORNER_R)
ext(lid, circ_sk(lid, posts, LIDHOLE_R), HT - 1.0, LID_T + 2.0, FO.CutFeatureOperation, "Schraubloecher")
ext(lid, circ_sk(lid, [(x_r503, y_head)], R503_HOLE/2), HT - 1.0, LID_T + 2.0, FO.CutFeatureOperation, "R503_Bohrung")
ext(lid, rect_sk(lid, x_nfc - POCKET_X/2, y_head - POCKET_Y/2, x_nfc + POCKET_X/2, y_head + POCKET_Y/2),
    HT - 0.5, POCKET_DEPTH + 0.5, FO.CutFeatureOperation, "NFC_Tasche")

# NFC marker: shallow ring on the outer lid face above the antenna (skin stays > 1 mm)
sk = lid.sketches.add(lid.xYConstructionPlane)
sk.sketchCurves.sketchCircles.addByCenterRadius(P(x_nfc, y_head), cm(MARK_R_OUT))
sk.sketchCurves.sketchCircles.addByCenterRadius(P(x_nfc, y_head), cm(MARK_R_IN))
ring = min((sk.profiles.item(i) for i in range(sk.profiles.count)), key=lambda pr: pr.areaProperties().area)
inp = lid.features.extrudeFeatures.createInput(ring, FO.CutFeatureOperation)
inp.startExtent = adsk.fusion.OffsetStartDefinition.create(VI.createByReal(cm(HT + LID_T - MARK_DEPTH)))
inp.setDistanceExtent(False, VI.createByReal(cm(MARK_DEPTH + 0.5)))
lid.features.extrudeFeatures.add(inp).name = "NFC_Markierung"

# ------------------------------------------------------------------ fit-check placeholders (hidden later)
ph_occ, ph = new_comp("Platzhalter_v2_Einbauten")
def block(x0, y0_, x1, y1, z0, h, nm):
    ext(ph, rect_sk(ph, x0, y0_, x1, y1), z0, h, FO.NewBodyFeatureOperation, nm)
    ph.bRepBodies.item(ph.bRepBodies.count - 1).name = nm
block(-SW_W/2, y_sw0 + CL, SW_W/2, y_sw0 + CL + SW_D, FLOOR, SW_H, "PH_Switch")
block(x_ol0, y_ol0 + CL, x_ol0 + OL_L, y_ol0 + CL + OL_W, FLOOR + OL_STANDOFF, OL_H, "PH_Olimex")
sk = ph.sketches.add(ph.xYConstructionPlane)
sk.sketchCurves.sketchCircles.addByCenterRadius(P(x_r503, y_head), cm(R503_BODY_D/2))
ext(ph, sk, HT - R503_BODY_L, R503_BODY_L, FO.NewBodyFeatureOperation, "PH_R503")
ph.bRepBodies.item(ph.bRepBodies.count - 1).name = "PH_R503"
block(x_nfc - AN_X/2, y_head - AN_Y/2, x_nfc + AN_X/2, y_head + AN_Y/2, HT, 0.6, "PH_NFC_Antenne")

# ------------------------------------------------------------------ report
def bb(b):
    x = b.boundingBox
    return [round(x.minPoint.x*10, 2), round(x.minPoint.y*10, 2), round(x.minPoint.z*10, 2),
            round(x.maxPoint.x*10, 2), round(x.maxPoint.y*10, 2), round(x.maxPoint.z*10, 2)]
report = {"outer_mm": [round(WO, 1), round(HO, 1), round(HT + LID_T, 1)], "inner_mm": [round(WI, 1), round(HI, 1), D_IN],
          "rows_y": {"switch": [round(y_sw0, 1), round(y_sw1, 1)], "olimex": [round(y_ol0, 1), round(y_ol1, 1)],
                     "head": [round(y_hd0, 1), round(y_hd1, 1)]},
          "tray": bb(tray_occ.bRepBodies.item(0)), "lid": bb(lid_occ.bRepBodies.item(0)),
          "tray_volume_mm3": round(tray_occ.bRepBodies.item(0).volume*1000, 0)}

# interference check: tray + lid vs placeholders
try:
    coll = adsk.core.ObjectCollection.create()
    for o in (tray_occ, lid_occ, ph_occ):
        for b in o.bRepBodies:
            coll.add(b)
    res = design.analyzeInterference(design.createInterferenceInput(coll))
    report["interferences"] = []
    for i in range(res.count):
        r = res.item(i)
        report["interferences"].append([r.entityOne.name, r.entityTwo.name, round(r.interferenceBody.volume*1000, 1)])
except Exception as ex:
    report["interference_error"] = str(ex)
print(json.dumps(report, ensure_ascii=False))
