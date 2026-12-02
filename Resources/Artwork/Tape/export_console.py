"""Render console components from a complete scene with shared secondary visibility."""
import bpy,math,json,os,sys,time
from mathutils import Vector
from pathlib import Path
ROOT=Path(__file__).parent
args=sys.argv[sys.argv.index('--')+1:] if '--' in sys.argv else []
scene_file=Path(args[0]) if args else ROOT/'complete.blend'
contract_file=Path(args[1]) if len(args)>1 else ROOT/'console-scene-contract.json'
bpy.ops.wm.open_mainfile(filepath=str(scene_file))
scene=bpy.context.scene;camera=scene.camera
contract=json.loads(contract_file.read_text());assets=contract['assets']
theta=math.radians(18);sine=math.sin(theta);cosine=math.cos(theta);ppu=320
scene.cycles.samples=40;scene.render.resolution_percentage=100
scene.render.film_transparent=True;scene.render.image_settings.file_format='PNG';scene.render.image_settings.color_mode='RGBA'
baseline={obj.name:(obj.hide_render,obj.visible_camera) for obj in scene.objects if obj.type=='MESH'}
groups={}
for obj in scene.objects:
 if obj.get('assetGroup'):groups.setdefault(str(obj.get('assetGroup')),[]).append(obj)
def bounds(objects):
 bpy.context.view_layer.update();deps=bpy.context.evaluated_depsgraph_get()
 ps=[ob.matrix_world@Vector(p) for src in objects for ob in [src.evaluated_get(deps)] for p in ob.bound_box]
 xs=[p.x for p in ps];qs=[p.y*sine+p.z*cosine for p in ps]
 return [min(xs),min(qs),max(xs),max(qs)]
def state(record,down):
 cap=bpy.data.objects[record['capObject']];cap.location=Vector(record['capUpLocationWorld'])+(Vector(record['capDownTranslationWorld']) if down else Vector((0,0,0)))
 bpy.context.view_layer.update()
def restore():
 for record in contract['keyStates'].values():state(record,False)
def primary(objects):
 names={obj.name for obj in objects}
 for name,(hidden,visible) in baseline.items():
  obj=bpy.data.objects[name];obj.hide_render=hidden;obj.visible_camera=name in names
  obj.visible_diffuse=obj.visible_glossy=obj.visible_shadow=obj.visible_transmission=True

def setup_frame(rect):
 x0,q0,x1,q1=rect;pad=12
 width=math.ceil((x1-x0)*ppu-1e-4)+pad*2;height=math.ceil((q1-q0)*ppu-1e-4)+pad*2
 cx=(x0+x1)*.5;cq=(q0+q1)*.5;target=Vector((cx,cq*sine,cq*cosine))
 scene.render.resolution_x=width;scene.render.resolution_y=height
 camera.data.ortho_scale=max(width,height)/ppu
 camera.location=target+Vector((0,-20*cosine,20*sine));camera.rotation_euler=(target-camera.location).to_track_quat('-Z','Y').to_euler()
 return width,height,cx,cq

def pixel(point,width,height,cx,cq):
 return [width*.5+ppu*(point[0]-cx),height*.5-ppu*(point[1]*sine+point[2]*cosine-cq)]

frames={}
for key_name in ('previous','play','shuffle'):
 record=contract['keyStates'][key_name];objects=groups[record['group']]
 state(record,False);up=bounds(objects);state(record,True);down=bounds(objects);state(record,False)
 frames[record['group']]=[min(up[0],down[0]),min(up[1],down[1]),max(up[2],down[2]),max(up[3],down[3])]
output={'schema':'MoonwakeConsoleAssets/2','sceneFile':str(scene_file),'pixelsPerWorldUnit':ppu,'projection':{'elevationDegrees':18,'sinElevation':sine,'cosElevation':cosine},'assets':{}}
for asset_id,item in assets.items():
 restore()
 if item.get('state')=='down':state(item['keyRecord'],True)
 objects=groups[item['group']];primary(objects)
 rect=frames.get(item['group']) or bounds(objects)
 width,height,cx,cq=setup_frame(rect)
 scene.render.filepath=str(ROOT/(asset_id+'-uncropped.png'));start=time.time();bpy.ops.render.render(write_still=True)
 entry={'file':asset_id+'.png','uncroppedFile':asset_id+'-uncropped.png','pixelSize':[width,height],
        'worldProjectionBounds':rect,'worldAnchor':item['worldAnchor'],'pivotPixels':pixel(item['worldAnchor'],width,height,cx,cq),
        'exportPPU':ppu,'renderSeconds':time.time()-start,**item['extra']}
 if entry.get('faceCenterWorld'):
  entry['faceCenterPixels']=pixel(entry['faceCenterWorld'],width,height,cx,cq)
 if asset_id=='tape_knob_front':
  entry['pointerPivotPixels']=entry['faceCenterPixels'];radius=entry['frontFaceRadiusWorld']*ppu
  entry['frontFaceRadiusPixels']=radius;entry['frontFaceProjectedRadiusPixels']=[radius,radius*cosine]
 output['assets'][asset_id]=entry
 (ROOT/'console-assets-uncropped.json').write_text(json.dumps(output,indent=2))
 print('CONSOLE_RENDER_READY',asset_id,width,height,round(entry['renderSeconds'],2),flush=True)
restore()
print('CONSOLE_NINE_RENDER_READY',flush=True)
