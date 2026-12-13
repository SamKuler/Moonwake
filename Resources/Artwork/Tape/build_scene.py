import bpy, math, json, os, sys
from mathutils import Vector

OUT=os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, OUT)
import projection
PPU=160
bpy.ops.object.select_all(action='SELECT'); bpy.ops.object.delete(use_global=False)
scene=bpy.context.scene
scene.render.engine='CYCLES'
scene.cycles.device='CPU'
scene.cycles.samples=32
scene.cycles.use_denoising=True
scene.cycles.max_bounces=7
scene.cycles.transparent_max_bounces=6
scene.render.film_transparent=True
scene.render.image_settings.file_format='PNG'
scene.render.image_settings.color_mode='RGBA'
scene.render.image_settings.color_depth='8'
scene.view_settings.view_transform='AgX'
scene.view_settings.look='AgX - Medium High Contrast'
scene.view_settings.exposure=0
scene.render.resolution_percentage=100
scene.world.use_nodes=True
scene.world.node_tree.nodes['Background'].inputs['Color'].default_value=(.22,.22,.22,1)
scene.world.node_tree.nodes['Background'].inputs['Strength'].default_value=.5

def mat(name,color,metal=0,rough=.3,brushing=None):
    m=bpy.data.materials.new(name); m.use_nodes=True
    n=m.node_tree.nodes; l=m.node_tree.links; p=n.get('Principled BSDF')
    p.inputs['Base Color'].default_value=(*color,1)
    p.inputs['Metallic'].default_value=metal
    p.inputs['Roughness'].default_value=rough
    if brushing:
        p.inputs['Anisotropic'].default_value=.55
        tex=n.new('ShaderNodeTexNoise'); tex.inputs['Scale'].default_value=1
        tex.inputs['Detail'].default_value=2
        coord=n.new('ShaderNodeTexCoord'); scale=n.new('ShaderNodeVectorMath'); scale.operation='MULTIPLY'
        scale.inputs[1].default_value=brushing
        l.new(coord.outputs['Generated'],scale.inputs[0]); l.new(scale.outputs[0],tex.inputs['Vector'])
        ramp=n.new('ShaderNodeValToRGB')
        ramp.color_ramp.elements[0].position=.12; ramp.color_ramp.elements[0].color=(*(v*.88 for v in color),1)
        ramp.color_ramp.elements[1].position=.88; ramp.color_ramp.elements[1].color=(*(min(v*1.09,1) for v in color),1)
        l.new(tex.outputs['Fac'],ramp.inputs[0]); l.new(ramp.outputs[0],p.inputs['Base Color'])
        bump=n.new('ShaderNodeBump'); bump.inputs['Strength'].default_value=.1; bump.inputs['Distance'].default_value=.0015
        l.new(tex.outputs['Fac'],bump.inputs['Height']); l.new(bump.outputs[0],p.inputs['Normal'])
    return m

steel=mat('Polished stainless steel',(.64,.67,.69),1,.28,(2,2,145))
cap=mat('Turned satin aluminium',(.58,.6,.61),1,.30,(80,80,3))
face=mat('Horizontal brushed aluminium',(.52,.54,.55),.95,.40,(3,3,210))
deck=mat('Anodised deck',(.32,.34,.35),.85,.43,(3,190,3))
dark=mat('Blackened steel',(.045,.047,.05),.9,.27)
reelmetal=mat('Reel graphite aluminium',(.16,.17,.175),1,.34,(60,60,2))
rubber=mat('Rubber',(.018,.019,.02),0,.62,(40,40,3))
tape=mat('Brown magnetic tape',(.035,.018,.013),.15,.42)
plastic=mat('Graphite polymer key',(.035,.039,.043),0,.32)
slotmat=mat('Recess shadow',(.005,.006,.007),0,.6)
bronze=mat('Dark nickel screw',(.21,.19,.15),1,.24)
groups={}

def register(obj,material,group):
    if material: obj.data.materials.append(material)
    if group:
        groups.setdefault(group,[]).append(obj)
        obj['assetGroup']=group
    return obj
def finish(obj,bevel=.03):
    if bevel:
        m=obj.modifiers.new('Machined edge bevel','BEVEL'); m.width=bevel; m.segments=3
    for p in obj.data.polygons:p.use_smooth=True
    m=obj.modifiers.new('Weighted surface normals','WEIGHTED_NORMAL'); m.keep_sharp=True; m.weight=50
    return obj
def box(name,loc,size,material,group,bevel=.03):
    bpy.ops.mesh.primitive_cube_add(size=1,location=loc);o=bpy.context.object;o.name=name;o.dimensions=size
    bpy.ops.object.transform_apply(location=False,rotation=False,scale=True)
    return finish(register(o,material,group),bevel)
def cyl(name,loc,radius,depth,material,group,bevel=.012,vertices=128):
    bpy.ops.mesh.primitive_cylinder_add(vertices=vertices,radius=radius,depth=depth,location=loc)
    o=bpy.context.object;o.name=name
    return finish(register(o,material,group),bevel)
def ring(name,loc,outer,inner,height,material,group):
    # True circular annulus; exact shared axis and even angular spacing.
    verts=[];faces=[];n=160
    for z,r in [(-height/2,outer),(height/2,outer),(-height/2,inner),(height/2,inner)]:
        for i in range(n):
            a=i*2*math.pi/n;verts.append((loc[0]+r*math.cos(a),loc[1]+r*math.sin(a),loc[2]+z))
    for i in range(n):
        j=(i+1)%n
        faces += [(i,j,n+j,n+i),(n+i,n+j,3*n+j,3*n+i),(2*n+i,3*n+i,3*n+j,2*n+j),(i,2*n+i,2*n+j,j)]
    me=bpy.data.meshes.new(name);me.from_pydata(verts,[],faces);me.update()
    o=bpy.data.objects.new(name,me);scene.collection.objects.link(o)
    return finish(register(o,material,group),.009)

def screw(x,y,z,group):
    cyl('Inset screw socket',(x,y,z),.052,.012,dark,group,.004)
    cyl('Nickel screw head',(x,y,z+.008),.035,.013,bronze,group,.003)
    box('Screw driver slot',(x,y,z+.016),(.045,.008,.004),slotmat,group,.001)

def guide(group,x,y,r=.34,h=1.04):
    cyl('Guide bearing foot',(x,y,.045),r*1.12,.09,dark,group)
    cyl('Guide lower flanged collar',(x,y,.097),r*1.10,.065,cap,group)
    cyl('Guide lower rim',(x,y,.145),r*1.02,.045,steel,group,.009)
    cyl('Polished continuous barrel',(x,y,(h+.17)/2),r*.94,h-.17,steel,group,.025)
    cyl('Top rim gasket',(x,y,h-.035),r,.034,dark,group,.006)
    cyl('Turned guide top cap',(x,y,h+.012),r*1.06,.092,cap,group,.024)
    # Fine circular recess on the horizontal cap reinforces the shared low angle.
    ring('Cap inset seat',(x,y,h+.059),r*.26,r*.21,.005,steel,group)
    screw(x,y,h+.064,group)

def head(group,x=0,y=-1.43):
    box('Head lower support',(x,y+.08,.09),(2.5,.75,.18),dark,group,.07)
    box('Head lower metal rail',(x,y-.02,.14),(2.53,.76,.10),cap,group,.05)
    box('Head bridge main extrusion',(x,y+.4,1.025),(4.3,.69,.24),face,group,.095).scale.y=.44/.69
    box('Head bridge underside',(x,y+.37,.88),(2.8,.63,.13),cap,group,.04).scale.y=.38/.63
    for side in [-1,1]:
        box('Bridge rear support',(x+side*1.46,y+.48,.5),(.28,.36,.82),dark,group,.035)
        screw(x+side*1.83,y+.4,1.151,group)
    box('Separate thin front head cover',(x,y-.42,.61),(1.65,.40,.96),face,group,.055).scale.y=.10/.40
    box('Headface upper bevel strip',(x,y-.475,1.045),(1.54,.014,.028),cap,group,.007)
    box('Headface bottom mounting shoe',(x,y-.47,.145),(.8,.20,.095),cap,group,.014)
    for side in [-1,1]:
        s=cyl('Front mounting screw',(x+side*.29,y-.576,.157),.025,.013,bronze,group,.003,64)
        s.rotation_euler.x=math.pi/2
    box('Head cover connecting roof',(x,y-.10,1.075),(1.65,.60,.04),face,group,.015)
    box('Actual magnetic contact block',(x,-1.570,.68),(.74,.20,.30),cap,group,.025)
    box('Magnetic head mounting pedestal',(x,-1.48,.315),(.65,.32,.43),dark,group,.025)

def pressure_roller(group,x,y):
    cyl('Rubber roller axle foot',(x,y,.08),.16,.16,steel,group)
    cyl('Rubber pressure roller',(x,y,.57),.19,.88,rubber,group,.025)
    cyl('Pressure roller cap',(x,y,1.025),.19,.065,cap,group,.02)
    screw(x,y,1.063,group)

def reel(group,x,y,rotation=0):
    z=.85;r=2.13
    cyl('Tape pack',(x,y,.68),1.83,.22,tape,group,.008)
    cyl('Lower reel plate',(x,y,.55),r,.040,dark,group,.01)
    p=cyl('Upper precision circular reel plate',(x,y,z),r,.052,reelmetal,group,.008,256)
    # Rounded, tangential slots in a physically circular flange.
    for i in range(3):
        a=rotation+i*2*math.pi/3
        verts=[]
        for h in [-.14,.14]:
            for r,t in [(1.10,-.22),(1.92,-.22),(1.92,.22),(1.10,.22)]:
                verts.append((x+r*math.cos(a+t),y+r*math.sin(a+t),z+h))
        mesh=bpy.data.meshes.new('Rounded wedge opening cutter');mesh.from_pydata(verts,[],[(0,3,2,1),(4,5,6,7),(0,1,5,4),(1,2,6,5),(2,3,7,6),(3,0,4,7)]);mesh.update()
        cutter=bpy.data.objects.new('Temporary wedge cutter',mesh);scene.collection.objects.link(cutter)
        finish(cutter,.06)
        bpy.context.view_layer.objects.active=cutter
        for mod in list(cutter.modifiers):
            bpy.ops.object.modifier_apply(modifier=mod.name)
        bpy.context.view_layer.objects.active=p
        m=p.modifiers.new('Reel ventilation opening','BOOLEAN');m.operation='DIFFERENCE';m.object=cutter
        bpy.ops.object.modifier_apply(modifier=m.name)
        bpy.data.objects.remove(cutter,do_unlink=True)
    ring('Reel centre fastening ring',(x,y,z+.03),.67,.49,.055,dark,group)
    ring('Satin hub grip',(x,y,z+.14),.55,.39,.21,cap,group)
    ring('Hub polished lip',(x,y,z+.25),.50,.385,.035,steel,group)
    box('Hub horizontal spindle grip',(x,y,z+.235),(.82,.085,.055),steel,group,.025)

def key(group,x,y,down=False):
    box('Transport key metal well',(x,y,.08),(.76,.72,.15),cap,group,.055)
    box('Transport key recess',(x,y,.17),(.67,.63,.07),slotmat,group,.035)
    box('Transport keycap',(x,y,.23 if down else .31),(.57,.53,.20),plastic,group,.038)

# Asset origins are deck contact centres; head origin is centre at its front/back layout origin.
guide('guide_tall',-2.63,-1.25)
guide('guide_short',-4.15,-1.10,.29,.88)
guide('guide_tall_right',2.63,-1.25)
guide('guide_short_right',4.15,-1.10,.29,.88)
head('head',0,-1.43)
pressure_roller('roller',-1.15,-1.48)
pressure_roller('roller_right',1.15,-1.48)
reel('reel_left',-2.47,1.52,.22)
reel('reel_right',2.47,1.52,-.12)
key('key_up',-.45,-2.55)
key('key_down',.45,-2.55,True)
for name,x,down in [('key_front_up',-1.25,False),('key_front_down',-.37,True),('key_front_up_2',.51,False),('key_front_down_2',1.39,True)]:
    key(name,0,0,down)
    for o in groups[name]:
        # Local +Z extends out of the front panel; local +Y goes up.
        from mathutils import Matrix
        rotation=Matrix.Rotation(math.pi/2,4,'X')
        o.matrix_world=Matrix.Translation((x,-2.72,-.53)) @ rotation @ o.matrix_world
def chassis():
    # The inclined face passes through the panel datum and meets the deck at z=0.
    lip = projection.lip
    bend_y = lip.y - lip.z * math.tan(projection.elevation)
    bottom = projection.panel @ (lip - Vector((0, 0, projection.panel_height)))
    profile = [(bend_y, 0), (bottom.y, bottom.z), (3.65, bottom.z), (3.65, 0)]
    vertices = [(x, y, z) for x in (-5, 5) for y, z in profile]
    faces = [(3, 2, 1, 0), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5),
             (2, 3, 7, 6), (3, 0, 4, 7)]
    mesh = bpy.data.meshes.new('Folded aluminium chassis')
    mesh.from_pydata(vertices, [], faces)
    shell = bpy.data.objects.new('Deck top and inclined face', mesh)
    scene.collection.objects.link(shell)
    finish(register(shell, deck, 'deck'), .075)
    mesh.materials.append(face)
    mesh.polygons[2].material_index = 1
    bevel = shell.modifiers['Machined edge bevel']
    bevel.material = 0
    bevel.segments = 6
    return shell

housing = chassis()
for x in [-4.75,4.75]:screw(x,-2.35,.008,'deck')

def area(name,loc,power,size,color=(1,1,1),shape='DISK',size_y=None):
    bpy.ops.object.light_add(type='AREA',location=loc);o=bpy.context.object;o.name=name
    o.data.energy=power;o.data.shape=shape;o.data.size=size
    if size_y is not None:o.data.size_y=size_y
    o.data.color=color;o.rotation_euler=(Vector((0,0,.4))-o.location).to_track_quat('-Z','Y').to_euler()
    return o
area('Large neutral left softbox',(-4,-4,7),1800,5.0,(1,1,1),'RECTANGLE',3.0)
area('Front vertical reflection card',(0,-7,3),180,7.5,(1,1,1),'RECTANGLE',1.3)
# A full-width reflection follows the bend while the moving parts retain their key light.
strip = area('Chassis strip softbox', (0,-3.9,5.8), 485, 14, shape='RECTANGLE', size_y=.75)
receivers = bpy.data.collections.new('Aluminium housing')
receivers.objects.link(housing)
strip.light_linking.receiver_collection = receivers

bpy.ops.object.camera_add()
camera=bpy.context.object
camera.name='Shared tape perspective camera'
scene.camera=camera
def setup_camera(width,height,ppu,target=(0,0,0)):
    projection.setup(scene,width,height,ppu,*projection.project(*target))
def render(path):
    scene.render.filepath=path;bpy.ops.render.render(write_still=True)

def world_stable_material(material,scale):
    nodes=material.node_tree.nodes;links=material.node_tree.links
    geo=nodes.new('ShaderNodeNewGeometry')
    mapping=nodes.new('ShaderNodeVectorMath');mapping.operation='MULTIPLY';mapping.inputs[1].default_value=scale
    links.new(geo.outputs['Position'],mapping.inputs[0])
    for node in list(nodes):
        if node.bl_idname=='ShaderNodeVectorMath' and node.name!=mapping.name and node.operation=='MULTIPLY':
            links.new(mapping.outputs[0],node.inputs[0])
    nodes['Principled BSDF'].inputs['Tangent'].default_value=(1,0,0)

world_stable_material(reelmetal,(1/4.26,1/4.26,1/.052))
handle_mat=steel.copy();handle_mat.name='World-stable handle steel'
world_stable_material(handle_mat,(1/.82,1/.085,1/.055))
for name in ['reel_left','reel_right']:
    for obj in groups[name]:
        if obj.name.startswith('Hub horizontal spindle grip'):
            obj.data.materials.clear();obj.data.materials.append(handle_mat)

guide_motion_offset=0.0
def make_transport(progress=.5,engagement=1.0):
    global guide_motion_offset
    offset=-.25*(1-max(0,min(1,engagement)))
    for group in ['guide_tall','guide_tall_right']:
        for obj in groups[group]:obj.location.y+=offset-guide_motion_offset
    guide_motion_offset=offset
    for name in ['tape_front','tape_rear_left','tape_rear_right']:
        for obj in groups.get(name,[]):bpy.data.objects.remove(obj,do_unlink=True)
        groups[name]=[]
    half=.003
    radii=[math.sqrt(.70**2+(1.83**2-.70**2)*(1-progress)),math.sqrt(.70**2+(1.83**2-.70**2)*progress)]
    for group,r in zip(['reel_left','reel_right'],radii):
        for obj in groups[group]:
            if obj.name.startswith('Tape pack'):obj.scale.x=r/1.83;obj.scale.y=r/1.83
    contacts=[(-2.47,1.52,radii[0]+half),(-4.15,-1.10,.2726+half),(-2.63,-1.25+offset,.3196+half),
              (-1.15,-1.48,.19+half),(1.15,-1.48,.19+half),(2.63,-1.25+offset,.3196+half),
              (4.15,-1.10,.2726+half),(2.47,1.52,radii[1]+half)]
    signs=[1,1,-1,1,1,-1,1,1]
    def tangent(i):
        a,b=contacts[i:i+2];sa,sb=signs[i:i+2]
        angle=math.atan2(b[1]-a[1],b[0]-a[0])-math.acos((sa*a[2]-sb*b[2])/math.hypot(b[0]-a[0],b[1]-a[1]))
        nx,ny=math.cos(angle),math.sin(angle)
        return ((a[0]+sa*nx*a[2],a[1]+sa*ny*a[2]),(b[0]+sb*nx*b[2],b[1]+sb*ny*b[2]),angle+(math.pi if sa<0 else 0),angle+(math.pi if sb<0 else 0))
    tangents=[tangent(i) for i in range(7)]
    def arc(i,start,end):
        cx,cy,r=contacts[i];turn=math.remainder(end-start,2*math.pi);steps=max(2,math.ceil(abs(turn)*96))
        return [(cx+math.cos(start+turn*j/steps)*r,cy+math.sin(start+turn*j/steps)*r) for j in range(1,steps+1)]
    left=[tangents[0][0],tangents[0][1]]+arc(1,tangents[0][3],-math.pi)
    front=[left[-1]]+arc(1,-math.pi,tangents[1][2])+[tangents[1][1]]
    for i in range(2,6):front+=arc(i,tangents[i-1][3],tangents[i][2])+[tangents[i][1]]
    front+=arc(6,tangents[5][3],0)
    right=[front[-1]]+arc(6,0,tangents[6][2])+[tangents[6][1]]
    for name,path in [('tape_front',front),('tape_rear_left',left),('tape_rear_right',right)]:
        verts=[(x,y,z) for x,y in path for z in [.57,.79]]
        faces=[(2*i,2*i+2,2*i+3,2*i+1) for i in range(len(path)-1)]
        mesh=bpy.data.meshes.new(name);mesh.from_pydata(verts,[],faces);mesh.update()
        obj=bpy.data.objects.new(name,mesh);scene.collection.objects.link(obj);register(obj,tape,name)
        solid=obj.modifiers.new('Tape physical thickness','SOLIDIFY');solid.thickness=.006;solid.offset=0
    path_length=sum(math.hypot(b[0]-a[0],b[1]-a[1]) for path in [left,front,right] for a,b in zip(path,path[1:]))
    wraps=[math.degrees(math.remainder(tangents[i][2]-tangents[i-1][3],2*math.pi)) for i in [2,5]]
    return {'progress':progress,'engagement':engagement,'packRadii':radii,'contacts':contacts,'sideSigns':signs,
            'pathLengthWorld':path_length,'silverGuideWrapDegrees':wraps,'silverGuideY':-1.25+offset}

transport=make_transport(.5)
engagement_helper=os.path.join(OUT,'engagement_geometry.py')
if os.path.exists(engagement_helper):
    import runpy
    runpy.run_path(engagement_helper)['add_tension_slots'](globals())
console_metadata={}
console_helper=os.path.join(OUT,'console_scene_setup.py')
if os.path.exists(console_helper):
    import runpy
    console_metadata=runpy.run_path(console_helper)['build_console'](globals())

setup_camera(1760,1000 if console_metadata else 760,160,(0,0,-.55 if console_metadata else .04))
scene.render.filepath=OUT+'/unified-mechanism-preview.png'
if '--skip-preview' not in sys.argv:
    for group in ['key_up','key_down']:
        for o in groups[group]:o.hide_render=True
    bpy.ops.wm.save_as_mainfile(filepath=OUT+'/unified-tape-scene.blend')
    render(scene.render.filepath)
metadata={'schema':'MoonwakeTapeAssets/1','projection':projection.contract(),'layout':{'reel_left':[-2.47,1.52,.85],'reel_right':[2.47,1.52,.85],'guide_tall':[-2.63,-1.25,0],'guide_short':[-3.55,-1.10,0],'guide_tall_right':[2.63,-1.25,0],'guide_short_right':[3.55,-1.10,0],'head':[0,-1.03,0],'roller':[-1.15,-1.48,0],'roller_right':[1.15,-1.48,0],'key_up':[-.45,-2.55,0],'key_down':[.45,-2.55,0],'key_front_up':[-1.25,-2.72,-.53],'key_front_down':[-.37,-2.72,-.53]},'physicalDimensions':{'guide_tall':{'radius':.34,'barrelContactRadius':.3196,'height':1.10},'guide_short':{'radius':.29,'barrelContactRadius':.2726,'height':.94},'roller':{'radius':.19,'height':1.08},'head':{'width':4.3,'height':1.165},'reel':{'radius':2.13,'plateZ':.85,'packRadiusMaximum':1.83,'packRadiusMinimum':.70,'packTopZ':.79,'packBottomZ':.57,'lowerPlateZ':.55},'tape':{'topZ':.79,'bottomZ':.57,'thicknessWorld':.006}},'colorManagement':{'workingSpace':'scene-linear Rec.709','outputSpace':'sRGB','viewTransform':'AgX','look':'AgX - Medium High Contrast','exposureEV':0,'alpha':'straight RGBA PNG'},'lighting':{'worldColorLinear':[.28,.31,.35],'worldStrength':.4,'lights':[{'name':o.name,'positionWorld':list(o.location),'energyWatts':o.data.energy,'colorLinear':list(o.data.color),'sizeWorld':o.data.size,'shape':o.data.shape,'sizeYWorld':o.data.size_y} for o in scene.objects if o.type=='LIGHT']},'assets':{}}
metadata['schema']='MoonwakeTapeLayerContract/2'
metadata['projection']['pixelsPerWorldUnit']=200
metadata['layout']['guide_short']=[-4.15,-1.10,0]
metadata['layout']['guide_short_right']=[4.15,-1.10,0]
metadata['layout']['head']=[0,-1.43,0]
for unused in ['key_up','key_down','key_front_up','key_front_down']:metadata['layout'].pop(unused,None)
metadata['physicalDimensions']['head'].update({'coverY':[-1.90,-1.80],'contactPlaneY':-1.670})
metadata['physicalDimensions']['tensionCarriage']={'travelWorld':.25,'pausedGuideY':-1.50,'engagedGuideY':-1.25,'axisWorld':[0,1,0]}
metadata['lighting']['worldColorLinear']=[.22,.22,.22]
metadata['lighting']['worldStrength']=.5
for light in metadata['lighting']['lights']:
    receiver = scene.objects[light['name']].light_linking.receiver_collection
    if receiver:
        light['receivers'] = [obj.name for obj in receiver.objects]
if not os.path.exists(OUT+'/asset-contract.json'):
    with open(OUT+'/asset-contract.json','w') as f:json.dump(metadata,f,indent=2)
print('MOONWAKE_PREVIEW_READY',scene.render.filepath,flush=True)

# Sprite export deliberately happens only after a visual pass on the shared scene.
