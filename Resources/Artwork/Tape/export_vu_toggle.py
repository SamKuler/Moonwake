"""Three physical VU-reference toggle positions in the shared console scene."""
import os,sys,runpy,math,json,time,hashlib
import bpy,numpy as np
from mathutils import Vector,Matrix
ROOT=os.path.dirname(os.path.abspath(__file__))
OUT=os.path.join(ROOT,'vu-toggle-v1');os.makedirs(OUT,exist_ok=True)
sys.argv.append('--skip-preview')
S=runpy.run_path(os.path.join(ROOT,'build_scene.py'))
scene=S['scene'];camera=scene.camera;groups=S['groups'];theta=math.radians(18);ppu=320
scene.cycles.samples=48;scene.render.use_persistent_data=True
group='vu_reference_toggle';x=0.0;panel_y=-2.73;z=-.22-1/math.cos(theta)
origin=Vector((x,panel_y,z));rotation=Matrix.Translation(origin)@Matrix.Rotation(math.pi/2,4,'X')
base=[]
base.append(S['cyl']('VU toggle circular mounting washer',(0,0,.015),.085,.028,S['cap'],group,.006,128))
base.append(S['cyl']('VU toggle mounting nut',(0,0,.040),.066,.036,S['steel'],group,.005,6))
base.append(S['cyl']('VU toggle dark pivot socket',(0,0,.065),.046,.038,S['dark'],group,.006,128))
bpy.context.view_layer.update()
for obj in base:obj.matrix_world=rotation@obj.matrix_world
pivot=Vector((x,panel_y-.078,z))
bpy.ops.mesh.primitive_uv_sphere_add(segments=48,ring_count=24,radius=.038,location=pivot)
ball=bpy.context.object;ball.name='VU toggle spherical pivot';S['register'](ball,S['steel'],group)
for poly in ball.data.polygons:poly.use_smooth=True
base.append(ball)

direction=Vector((0,-1,0));length=.180;start=pivot+direction*.015
bpy.ops.mesh.primitive_cone_add(vertices=96,radius1=.018,radius2=.027,depth=length,location=start+direction*length/2)
rod=bpy.context.object;rod.name='VU toggle tapered metal lever';rod.rotation_euler=direction.to_track_quat('Z','Y').to_euler()
S['register'](rod,S['steel'],group);S['finish'](rod,.007)
tip_centre=pivot+direction*.220
bpy.ops.mesh.primitive_uv_sphere_add(segments=48,ring_count=24,radius=1,location=tip_centre)
tip=bpy.context.object;tip.name='VU toggle rounded metal grip';tip.scale=(.034,.034,.043);tip.rotation_euler=direction.to_track_quat('Z','Y').to_euler()
S['register'](tip,S['cap'],group)
for poly in tip.data.polygons:poly.use_smooth=True
bpy.context.view_layer.update();moving=[rod,tip];neutral={obj:obj.matrix_world.copy() for obj in moving}

def pose(angle_degrees):
    motion=Matrix.Translation(pivot)@Matrix.Rotation(-math.radians(angle_degrees),4,'X')@Matrix.Translation(-pivot)
    for obj in moving:obj.matrix_world=motion@neutral[obj]
    bpy.context.view_layer.update()
    return motion@tip_centre

def bounds(objects):
    deps=bpy.context.evaluated_depsgraph_get()
    points=[o.matrix_world@Vector(v) for obj in objects for o in [obj.evaluated_get(deps)] for v in o.bound_box]
    xs=[p.x for p in points];qs=[p.y*math.sin(theta)+p.z*math.cos(theta) for p in points]
    return [min(xs),min(qs),max(xs),max(qs)]

poses=[('up',40,-18),('middle',0,-12),('down',-40,-6)]
rects=[]
for _,angle,_ in poses:pose(angle);rects.append(bounds(groups[group]))
rect=[min(r[0] for r in rects),min(r[1] for r in rects),max(r[2] for r in rects),max(r[3] for r in rects)]
x0,q0,x1,q1=rect;pad=4;width=math.ceil((x1-x0)*ppu-1e-4)+pad*2;height=math.ceil((q1-q0)*ppu-1e-4)+pad*2
cx=(x0+x1)/2;cq=(q0+q1)/2;target=Vector((cx,cq*math.sin(theta),cq*math.cos(theta)))
S['setup_camera'](width,height,ppu,target)
def pixel(point):return [width/2+ppu*(point[0]-cx),height/2-ppu*(point[1]*math.sin(theta)+point[2]*math.cos(theta)-cq)]
def pixel_rect(r):
    a=[width/2+ppu*(r[0]-cx),height/2-ppu*(r[3]-cq)];b=[width/2+ppu*(r[2]-cx),height/2-ppu*(r[1]-cq)]
    return [a[0],a[1],b[0]-a[0],b[1]-a[1]]
face_bounds=pixel_rect(bounds(base));all_bounds=[]
contract={'schema':'MoonwakeVUToggleAssets/1','mechanism':'three-detent metal bat lever on a spherical pivot',
    'recommendedIconLogicalSize':[20,42],'recommendedControlLogicalSize':[36,64],
    'labelSlot':{'side':'right','widthLogical':14,'gapLogical':2,'labels':[-18,-12,-6]},'assets':{}}
for index,(state,angle,value) in enumerate(poses):
    tip_point=pose(angle)
    for obj in scene.objects:
        if obj.type=='MESH':
            obj.visible_camera=obj in groups[group]
            obj.visible_diffuse=True;obj.visible_glossy=True;obj.visible_shadow=True;obj.visible_transmission=True
    name='tape_vu_toggle_'+state;path=os.path.join(OUT,name+'.png')
    scene.render.filepath=path;bpy.ops.render.render(write_still=True)
    image=bpy.data.images.load(path,check_existing=False);data=np.empty(width*height*4,dtype=np.float32);image.pixels.foreach_get(data);bpy.data.images.remove(image)
    yy,xx=np.where(data.reshape(height,width,4)[:,:,3]>0)
    visible=[int(xx.min()),int(height-1-yy.max()),int(xx.max()-xx.min()+1),int(yy.max()-yy.min()+1)];all_bounds.append(visible)
    contract['assets'][name]={'file':name+'.png','kind':'projected-component','pixelSize':[width,height],
        'worldAnchor':list(pivot),'pivotPixels':pixel(pivot),'mechanicalPivotPixels':pixel(pivot),
        'faceBoundsPixels':face_bounds,'leverTipPixels':pixel(tip_point),'visibleBounds':visible,
        'exportPPU':ppu,'worldProjectionBounds':rect,'poseIndex':index,'uiNormalizedValue':1-index/2,'referenceLevelDbFS':value,
        'leverAngleDegrees':angle,'sharedCanvasStates':['up','middle','down'],'scalePolicy':'uniform','alpha':'straight',
        'lightingPolicy':'full shared scene secondary visibility retained; primary visibility selects the physical switch',
        'sha256':hashlib.sha256(open(path,'rb').read()).hexdigest()}
    print('VU_TOGGLE_READY',name,width,height,flush=True)
ux=min(b[0] for b in all_bounds);uy=min(b[1] for b in all_bounds)
contract['unionVisibleBounds']=[ux,uy,max(b[0]+b[2] for b in all_bounds)-ux,max(b[1]+b[3] for b in all_bounds)-uy]
contract['labelSlot']['leverTipYFractions']=[entry['leverTipPixels'][1]/height for entry in contract['assets'].values()]
with open(os.path.join(OUT,'vu-toggle-contract.json'),'w') as f:json.dump(contract,f,indent=2)
print('THREE_POSITION_VU_TOGGLE_READY',flush=True)
