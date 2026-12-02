"""Fixed precision slide housings for the two tension guide carriages."""
import math

def add_tension_slots(context):
    bpy=context['bpy'];scene=context['scene'];groups=context['groups']
    if groups.get('tension_slots'):return groups['tension_slots']
    group='tension_slots';groups[group]=[]
    def outline(cx,cy,r,half_travel=.125,n=64):
        return [(cx+r*math.cos(math.pi*i/n),cy+half_travel+r*math.sin(math.pi*i/n)) for i in range(n+1)]+[(cx+r*math.cos(math.pi+math.pi*i/n),cy-half_travel+r*math.sin(math.pi+math.pi*i/n)) for i in range(n+1)]
    def capsule(name,cx,cy,r,z0,z1,material):
        path=outline(cx,cy,r);n=len(path)
        vertices=[(x,y,z) for z in [z0,z1] for x,y in path]
        faces=[tuple(range(n-1,-1,-1)),tuple(range(n,2*n))]+[(i,(i+1)%n,(i+1)%n+n,i+n) for i in range(n)]
        mesh=bpy.data.meshes.new(name);mesh.from_pydata(vertices,[],faces);mesh.update()
        obj=bpy.data.objects.new(name,mesh);scene.collection.objects.link(obj)
        context['register'](obj,material,group);context['finish'](obj,.004)
        return obj
    for side,cx in [('left',-2.63),('right',2.63)]:
        cy=-1.375;outer=outline(cx,cy,.49);inner=outline(cx,cy,.405);n=len(outer)
        vertices=[(x,y,z) for path,z in [(outer,-.004),(outer,.050),(inner,-.004),(inner,.050)] for x,y in path]
        faces=[]
        for i in range(n):
            j=(i+1)%n
            faces.extend([(i,j,n+j,n+i),(n+i,n+j,3*n+j,3*n+i),(2*n+i,3*n+i,3*n+j,2*n+j),(i,2*n+i,2*n+j,j)])
        mesh=bpy.data.meshes.new('Tension carriage slide rim '+side);mesh.from_pydata(vertices,[],faces);mesh.update()
        obj=bpy.data.objects.new('Tension carriage slide rim '+side,mesh);scene.collection.objects.link(obj)
        context['register'](obj,context['cap'],group);context['finish'](obj,.008)
        capsule('Recessed dark carriage track '+side,cx,cy,.405,-.004,.008,context['dark'])
        for end in [-1,1]:
            y=cy+end*.574
            context['cyl']('Slide fastener '+side,(cx,y,.055),.025,.010,context['bronze'],group,.003,64)
            context['box']('Slide fastener slot '+side,(cx,y,.061),(.031,.005,.003),context['slotmat'],group,.001)
    return groups[group]
