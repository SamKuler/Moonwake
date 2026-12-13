"""Render console components from a complete scene with shared secondary visibility."""
import bpy,math,json,os,sys,time
from mathutils import Vector
from pathlib import Path
ROOT=Path(__file__).parent
sys.path.insert(0,str(ROOT))
import projection
args=sys.argv[sys.argv.index('--')+1:] if '--' in sys.argv else []
scene_file=Path(args[0]) if args else ROOT/'complete.blend'
contract_file=Path(args[1]) if len(args)>1 else ROOT/'console-scene-contract.json'
bpy.ops.wm.open_mainfile(filepath=str(scene_file))
scene=bpy.context.scene;camera=scene.camera
contract=json.loads(contract_file.read_text());assets=contract['assets']
ppu=320
scene.cycles.samples=40;scene.render.resolution_percentage=100
scene.render.film_transparent=True;scene.render.image_settings.file_format='PNG';scene.render.image_settings.color_mode='RGBA'
baseline={obj.name:(obj.hide_render,obj.visible_camera) for obj in scene.objects if obj.type=='MESH'}
groups={}
for obj in scene.objects:
 if obj.get('assetGroup'):groups.setdefault(str(obj.get('assetGroup')),[]).append(obj)
bounds = projection.bounds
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

def pixel(point,width,height,cx,cq):
 x,q=projection.project(*point)
 return [width*.5+ppu*(x-cx),height*.5-ppu*(q-cq)]

frames={}
for key_name in ('previous','play','shuffle'):
 record=contract['keyStates'][key_name];objects=groups[record['group']]
 state(record,False);up=bounds(objects);state(record,True);down=bounds(objects);state(record,False)
 frames[record['group']]=[min(up[0],down[0]),min(up[1],down[1]),max(up[2],down[2]),max(up[3],down[3])]
output={'schema':'MoonwakeConsoleAssets/2','sceneFile':str(scene_file),'pixelsPerWorldUnit':ppu,'projection':projection.contract(),'assets':{}}
for asset_id,item in assets.items():
 restore()
 if item.get('state')=='down':state(item['keyRecord'],True)
 objects=groups[item['group']];primary(objects)
 rect=frames.get(item['group']) or bounds(objects)
 width,height=projection.frame(scene,rect,item['worldAnchor'],ppu,pad=12)['frameSize']
 cx,cq=(rect[0]+rect[2])/2,(rect[1]+rect[3])/2
 scene.render.filepath=str(ROOT/(asset_id+'-uncropped.png'));start=time.time();bpy.ops.render.render(write_still=True)
 entry={'file':asset_id+'.png','uncroppedFile':asset_id+'-uncropped.png','pixelSize':[width,height],
        'worldProjectionBounds':rect,'worldAnchor':item['worldAnchor'],'pivotPixels':pixel(item['worldAnchor'],width,height,cx,cq),
        'exportPPU':ppu,**item['extra']}
 if entry.get('faceCenterWorld'):
  entry['faceCenterPixels']=pixel(entry['faceCenterWorld'],width,height,cx,cq)
 if asset_id=='tape_knob_front':
  entry['pointerPivotPixels']=entry['faceCenterPixels'];radius=entry['frontFaceRadiusWorld']*ppu
  x,y,z=entry['faceCenterWorld'];radius*=projection.project(1,y,z)[0]
  entry['frontFaceRadiusPixels']=radius;entry['frontFaceProjectedRadiusPixels']=[radius,radius]
 output['assets'][asset_id]=entry
 (ROOT/'console-assets-uncropped.json').write_text(json.dumps(output,indent=2))
 print('CONSOLE_RENDER_READY',asset_id,width,height,round(time.time()-start,2),flush=True)
restore()
print('CONSOLE_CONTROLS_READY',flush=True)
