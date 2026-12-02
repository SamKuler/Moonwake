"""Bake synchronized tension-carriage and deck-shadow position atlases."""
import argparse,json,math,os,runpy,sys,time
from pathlib import Path
import bpy,numpy as np
from mathutils import Vector

parser=argparse.ArgumentParser()
parser.add_argument('--output-dir',default=str(Path(__file__).resolve().parent/'engagement-v1'/'atlas'))
parser.add_argument('--metal',action='store_true')
args=parser.parse_args(sys.argv[sys.argv.index('--')+1:] if '--' in sys.argv else [])
root=Path(__file__).resolve().parent;out=Path(args.output_dir);(out/'frames').mkdir(parents=True,exist_ok=True)
sys.argv.append('--skip-preview')
S=runpy.run_path(str(root/'build_scene.py'))
runpy.run_path(str(root/'engagement_geometry.py'))['add_tension_slots'](S)
scene=S['scene'];camera=scene.camera;groups=S['groups'];theta=math.radians(18);ppu=200
scene.cycles.samples=40;scene.render.use_persistent_data=True
scene.render.threads_mode='FIXED';scene.render.threads=6
if args.metal:
    prefs=bpy.context.preferences.addons['cycles'].preferences
    prefs.compute_device_type='METAL';prefs.get_devices()
    for device in prefs.devices:device.use=device.type=='METAL'
    if not any(device.use for device in prefs.devices):raise RuntimeError('Metal render device unavailable')
    scene.cycles.device='GPU'
    print('ENGAGEMENT_DEVICE',[device.name for device in prefs.devices if device.use],flush=True)

def layer_objects(kind):
    if kind=='tape_deck_lower':
        deck=[o for o in groups['deck'] if o.name.startswith(('Deck top','Inset screw socket','Nickel screw head','Screw driver slot'))]
        lower=[o for side in ['left','right'] for o in groups['reel_'+side] if o.name.startswith('Lower reel plate')]
        return deck+lower+groups['tension_slots']
    return [o for name in ['guide_tall','guide_tall_right','guide_short','guide_short_right','roller','roller_right','head','tape_front'] for o in groups[name]]

def bounds(objects):
    bpy.context.view_layer.update();deps=bpy.context.evaluated_depsgraph_get()
    pts=[o.matrix_world@Vector(v) for src in objects for o in [src.evaluated_get(deps)] for v in o.bound_box]
    xs=[v.x for v in pts];qs=[v.y*math.sin(theta)+v.z*math.cos(theta) for v in pts]
    return [min(xs),min(qs),max(xs),max(qs)]

def set_frame(rect):
    x0,q0,x1,q1=rect;w=math.ceil((x1-x0)*ppu-1e-4)+32;h=math.ceil((q1-q0)*ppu-1e-4)+32
    cx=(x0+x1)/2;cq=(q0+q1)/2;target=Vector((cx,cq*math.sin(theta),cq*math.cos(theta)))
    scene.render.resolution_x=w;scene.render.resolution_y=h;scene.render.resolution_percentage=100
    camera.data.ortho_scale=max(w,h)/ppu
    camera.location=target+Vector((0,-20*math.cos(theta),20*math.sin(theta)))
    camera.rotation_euler=(target-camera.location).to_track_quat('-Z','Y').to_euler()
    return [w,h],[w/2-ppu*cx,h/2+ppu*cq]

def primary(objects):
    wanted=set(objects)
    for obj in scene.objects:
        if obj.type!='MESH':continue
        obj.visible_camera=obj in wanted
        obj.visible_diffuse=True;obj.visible_glossy=True;obj.visible_shadow=True;obj.visible_transmission=True

def visible_bounds(path):
    image=bpy.data.images.load(str(path),check_existing=False);w,h=image.size[:]
    data=np.empty(w*h*4,dtype=np.float32);image.pixels.foreach_get(data);bpy.data.images.remove(image)
    yy,xx=np.where(data.reshape(h,w,4)[:,:,3]>0)
    return [int(xx.min()),int(h-1-yy.max()),int(xx.max()-xx.min()+1),int(yy.max()-yy.min()+1)]

kinds=['tape_deck_lower','tape_front_kit'];rects={kind:[] for kind in kinds};states=[]
for index in range(21):
    states.append(S['make_transport'](.5,index/20))
    for kind in kinds:rects[kind].append(bounds(layer_objects(kind)))
contract={'schema':'MoonwakeTapeEngagementExport/1','mechanism':'sliding tension-guide carriages',
    'motion':{'pausedY':-1.50,'engagedY':-1.25,'travelWorld':.25,'axisWorld':[0,1,0]},'assets':{},'states':states}
for kind in kinds:
    union=[min(r[0] for r in rects[kind]),min(r[1] for r in rects[kind]),max(r[2] for r in rects[kind]),max(r[3] for r in rects[kind])]
    size,pivot=set_frame(union)
    contract['assets'][kind]={'file':kind+'_engagement_atlas.png','kind':'linear-atlas','frameSize':size,
        'frameCount':21,'columns':3,'rows':7,'pixelSize':[size[0]*3,size[1]*7],
        'positionRange':[0,1],'positionStep':.05,'positionDirection':1,'stateNames':['released','engaged'],
        'worldAnchor':[0,0,0],'pivotPixels':pivot,'exportPPU':ppu,'worldProjectionBounds':union,
        'frames':[],'frameVisibleBounds':[],'alpha':'straight','scalePolicy':'uniform',
        'lightingPolicy':'same complete scene in both passes; current carriage position determines contact shadows and reflections'}
(out/'atlas-contract.json').write_text(json.dumps(contract,indent=2))
print('ENGAGEMENT_CONTRACT_READY',{k:(v['frameSize'],v['pivotPixels'],v['pixelSize']) for k,v in contract['assets'].items()},flush=True)
started=time.monotonic()
for index in range(21):
    S['make_transport'](.5,index/20)
    for kind in kinds:
        entry=contract['assets'][kind];set_frame(entry['worldProjectionBounds']);primary(layer_objects(kind))
        path=out/'frames'/('%s-%03d.png'%(kind,index));scene.render.filepath=str(path)
        bpy.ops.render.render(write_still=True)
        entry['frames'].append(str(path.relative_to(out)));entry['frameVisibleBounds'].append(visible_bounds(path))
        boxes=entry['frameVisibleBounds'];x0=min(b[0] for b in boxes);y0=min(b[1] for b in boxes)
        entry['visibleBounds']=[x0,y0,max(b[0]+b[2] for b in boxes)-x0,max(b[1]+b[3] for b in boxes)-y0]
    (out/'atlas-contract.json').write_text(json.dumps(contract,indent=2))
    print('ENGAGEMENT_PROGRESS',index+1,21,round(time.monotonic()-started,1),flush=True)
print('ENGAGEMENT_FRAMES_READY',round(time.monotonic()-started,1),flush=True)
