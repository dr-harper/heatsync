"""Draw the case: an exploded view with the board in it, the assembly at an angle, the lid from the
front, the base from the back, the front with the lid see-through, and two sections (through the
field terminal's wire entry and screw slot; through the screw and its bosses). PNGs into docs/.

    ./case.sh          # runs this after the check

Headless: VTK (which CadQuery brings) renders off screen, no window and no display needed. The
case's parts come from case/*.step and the board's bodies from build/case/*.stl, which case.py
writes; the sections are cut in CadQuery first.

Ported from emonhp-esp32's hardware/tools/case_render.py (OpenEnergyMonitor, CC-BY-SA-4.0),
without its display and label.
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import cadquery as cq
import case_geom as g
import vtk

COLOURS = {
    "base": (0.30, 0.30, 0.32),
    "lid": (0.36, 0.36, 0.38),
    "pcb": (0.08, 0.42, 0.18),
    "components": (0.78, 0.78, 0.80),
    "plugs": (0.15, 0.62, 0.25),
}
BACKGROUND = (1.0, 1.0, 1.0)


def polydata_from_stl(path):
    reader = vtk.vtkSTLReader()
    reader.SetFileName(str(path))
    reader.Update()
    return reader.GetOutput()


def polydata_from_shape(shape, tolerance=0.05):
    tmp = g.BUILD / "_render_tmp.stl"
    cq.exporters.export(shape, str(tmp), tolerance=tolerance, angularTolerance=0.3)
    out = polydata_from_stl(tmp)
    tmp.unlink()
    return out


def actor(poly, colour, offset=(0, 0, 0), opacity=1.0, edges=True):
    normals = vtk.vtkPolyDataNormals()
    normals.SetInputData(poly)
    normals.SetFeatureAngle(35)
    normals.SplittingOn()
    mapper = vtk.vtkPolyDataMapper()
    mapper.SetInputConnection(normals.GetOutputPort())
    a = vtk.vtkActor()
    a.SetMapper(mapper)
    prop = a.GetProperty()
    prop.SetColor(*colour)
    prop.SetOpacity(opacity)
    prop.SetAmbient(0.25)
    prop.SetDiffuse(0.75)
    prop.SetSpecular(0.15)
    a.SetPosition(*offset)
    out = [a]
    if edges and opacity > 0.99:
        fe = vtk.vtkFeatureEdges()
        fe.SetInputData(poly)
        fe.BoundaryEdgesOn()
        fe.FeatureEdgesOn()
        fe.SetFeatureAngle(35)
        fe.ManifoldEdgesOff()
        fe.NonManifoldEdgesOff()
        em = vtk.vtkPolyDataMapper()
        em.SetInputConnection(fe.GetOutputPort())
        em.ScalarVisibilityOff()
        ea = vtk.vtkActor()
        ea.SetMapper(em)
        ea.GetProperty().SetColor(0.05, 0.05, 0.05)
        ea.GetProperty().SetLineWidth(1.2)
        ea.SetPosition(*offset)
        out.append(ea)
    return out


def render(actors, path, camera, size=(1600, 1200), parallel=False, label=None, zoom=1.3):
    ren = vtk.vtkRenderer()
    ren.SetBackground(*BACKGROUND)
    for a in actors:
        ren.AddActor(a)
    win = vtk.vtkRenderWindow()
    win.SetOffScreenRendering(1)
    win.AddRenderer(ren)
    win.SetSize(*size)
    cam = ren.GetActiveCamera()
    pos, focal, up = camera
    cam.SetPosition(*pos)
    cam.SetFocalPoint(*focal)
    cam.SetViewUp(*up)
    ren.ResetCamera()
    if parallel:
        # Fit the content's extent across the view, not its bounding sphere.
        cam.ParallelProjectionOn()
        b = ren.ComputeVisiblePropBounds()
        corners = [(x, y, z) for x in b[:2] for y in b[2:4] for z in b[4:]]
        view = vtk.vtkMatrix4x4()
        view.DeepCopy(cam.GetViewTransformMatrix())
        pts = [view.MultiplyPoint(c + (1.0,)) for c in corners]
        w = max(q[0] for q in pts) - min(q[0] for q in pts)
        h = max(q[1] for q in pts) - min(q[1] for q in pts)
        cam.SetParallelScale(max(h / 2, w / 2 * size[1] / size[0]) * 1.12)
    else:
        cam.Zoom(zoom)
    light = vtk.vtkLight()
    light.SetLightTypeToCameraLight()
    light.SetPosition(0.6, 1.0, 1.0)
    light.SetIntensity(0.5)
    ren.AddLight(light)
    if label:
        text = vtk.vtkTextActor()
        text.SetInput(label)
        text.GetTextProperty().SetFontSize(22)
        text.GetTextProperty().SetColor(0.1, 0.1, 0.1)
        text.SetPosition(16, 16)
        ren.AddViewProp(text)
    win.Render()
    grab = vtk.vtkWindowToImageFilter()
    grab.SetInput(win)
    grab.ReadFrontBufferOff()
    grab.Update()
    writer = vtk.vtkPNGWriter()
    writer.SetFileName(str(path))
    writer.SetInputConnection(grab.GetOutputPort())
    writer.Write()
    print("  " + str(Path(path).relative_to(g.ROOT)))


def section(shapes, x):
    """Each (name, shape) cut at board x, keeping x >= it, with the faces on the cut."""
    big = 1000.0
    keep = cq.Solid.makeBox(big, 2 * big, 2 * big, cq.Vector(x, -big, -big))
    out = []
    for name, shape in shapes:
        part = shape.intersect(keep)
        if part.Volume() < 1e-6:
            continue
        faces = [f for f in part.Faces()
                 if abs(f.BoundingBox().xmin - x) < 1e-4 and abs(f.BoundingBox().xmax - x) < 1e-4]
        out.append((name, part, cq.Compound.makeCompound(faces) if faces else None))
    return out


def section_actors(cut, offset):
    """A section's solids, and their cut faces a shade lighter and nudged towards the viewer."""
    actors = []
    for name, shape, faces in cut:
        actors += actor(polydata_from_shape(shape, 0.03), COLOURS[name])
        if faces is not None:
            light = tuple(min(1.0, c * 0.55 + 0.45) for c in COLOURS[name])
            actors += actor(polydata_from_shape(faces, 0.03), light, offset, edges=False)
    return actors


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--size", type=int, default=1600)
    args = parser.parse_args()
    p = g.params()
    feat = g.features()
    geo = g.load_json(g.GEOMETRY)
    size = (args.size, int(args.size * 0.75))
    base = cq.importers.importStep(str(g.OUT / (g.NAME + "-base.step"))).val()
    lid = cq.importers.importStep(str(g.OUT / (g.NAME + "-lid.step"))).val()
    polys = {n: polydata_from_stl(g.BUILD / (n + ".stl")) for n in ("pcb", "components", "plugs")}
    polys["base"] = polydata_from_shape(base)
    polys["lid"] = polydata_from_shape(lid)
    cx = (geo["outer"][0] + geo["outer"][2]) / 2
    cy = -(geo["outer"][1] + geo["outer"][3]) / 2
    g.DOCS.mkdir(parents=True, exist_ok=True)
    print("case_render:")

    # Exploded, from above the front, right and below.
    lift = {"base": 0, "pcb": 22, "components": 22, "plugs": 22, "lid": 50}
    actors = []
    for name, dz in lift.items():
        actors += actor(polys[name], COLOURS[name], (0, 0, dz))
    render(actors, g.DOCS / "case-exploded.png", ((cx + 120, cy - 170, 140), (cx, cy, 20), (0, 0, 1)), size, zoom=1.0,
           label="exploded: base, board with plugs home, lid")

    # Assembled, from the front at an angle.
    actors = []
    for name in ("base", "lid", "pcb", "components", "plugs"):
        actors += actor(polys[name], COLOURS[name])
    render(actors, g.DOCS / "case-assembled.png", ((cx + 80, cy - 130, 110), (cx, cy, 5), (0, 0, 1)), size,
           label="assembled, plugs home")

    # The lid from the front, the base from the back, and the front with the lid see-through.
    ow, oh = geo["outer"][2] - geo["outer"][0], geo["outer"][3] - geo["outer"][1]
    tall = (int(size[1] * ow / oh * 1.1), size[1])
    render(actor(polys["lid"], COLOURS["lid"]), g.DOCS / "case-lid-front.png", ((cx, cy, 300), (cx, cy, 0), (0, 1, 0)),
           tall, parallel=True, label="lid, front")
    render(actor(polys["base"], COLOURS["base"]), g.DOCS / "case-base-back.png", ((cx, cy, -300), (cx, cy, 0), (0, 1, 0)),
           tall, parallel=True, label="base, back (seen from behind)")
    actors = actor(polys["lid"], COLOURS["lid"], opacity=0.35, edges=False)
    for name in ("base", "pcb", "components", "plugs"):
        actors += actor(polys[name], COLOURS[name], edges=name != "components")
    render(actors, g.DOCS / "case-xray-front.png", ((cx, cy, 300), (cx, cy, 0), (0, 1, 0)), tall, parallel=True,
           label="front, lid see-through")

    # Sections, from the STEP-quality solids.
    pcb, parts = g.load_board(feat)
    lv = g.levels(p, feat, g.measured_heights(parts, feat["board"]["thickness"]))
    solids = [("base", base), ("lid", lid), ("pcb", pcb), ("components", g.fuse([s for _, s in parts])),
              ("plugs", g.fuse(list(g.plugs(p, feat, lv).values())))]
    screws = g.terminal_screws(feat)
    hole = feat["parts"]["hole"]
    wide = (size[0], int(size[0] * 0.5))
    for x, stem, what in ((screws[1][0], "case-section-terminal", "the field terminal's wire entry and screw slot"),
                          (hole["x"], "case-section-screw", "the screw, the bosses and the board between them")):
        actors = section_actors(section(solids, x), (-0.05, 0, 0))
        render(actors, g.DOCS / (stem + ".png"), ((x - 300, cy, lv["ceiling"] / 2), (x, cy, lv["ceiling"] / 2), (0, 0, 1)),
               wide, parallel=True, label=f"section at x = {x:.2f} through {what}: top edge left, bottom edge right, front up")
    return 0


if __name__ == "__main__":
    sys.exit(main())
