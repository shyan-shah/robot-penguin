import sys, os, json
from OCP.STEPControl import STEPControl_Reader
from OCP.TopExp import TopExp_Explorer
from OCP.TopAbs import TopAbs_SOLID
from OCP.BRepMesh import BRepMesh_IncrementalMesh
from OCP.StlAPI import StlAPI_Writer
from OCP.Bnd import Bnd_Box
from OCP.BRepBndLib import BRepBndLib
from OCP.GProp import GProp_GProps
from OCP.BRepGProp import BRepGProp
from OCP.TopoDS import TopoDS
r = STEPControl_Reader(); assert r.ReadFile(sys.argv[1]) == 1
r.TransferRoots(); shape = r.OneShape()
ex = TopExp_Explorer(shape, TopAbs_SOLID); i = 0; info = []
while ex.More():
    s = ex.Current()
    b = Bnd_Box(); BRepBndLib.Add_s(s, b); mn=b.CornerMin(); mx=b.CornerMax(); x0,y0,z0,x1,y1,z1 = mn.X(),mn.Y(),mn.Z(),mx.X(),mx.Y(),mx.Z()
    g = GProp_GProps(); BRepGProp.VolumeProperties_s(s, g)
    BRepMesh_IncrementalMesh(s, 0.06, False, 0.25, True)
    w = StlAPI_Writer(); w.Write(s, f"mesh/s{i:03d}.stl")
    info.append(dict(i=i, vol=round(g.Mass(),1), lo=[round(x0,1),round(y0,1),round(z0,1)], hi=[round(x1,1),round(y1,1),round(z1,1)],
                     size=[round(x1-x0,1),round(y1-y0,1),round(z1-z0,1)]))
    i += 1; ex.Next()
json.dump(info, open("mesh/info.json","w"), indent=0)
for d in info: print(d)
