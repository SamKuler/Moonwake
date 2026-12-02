import os,sys,runpy,json,bpy
ROOT=os.path.dirname(os.path.abspath(__file__))
OUT=os.path.join(ROOT,'shared-scene-v2');os.makedirs(OUT,exist_ok=True)
sys.argv.append('--skip-preview')
S=runpy.run_path(os.path.join(ROOT,'build_scene.py'))
scene=S['scene'];scene.cycles.samples=40
meta=S['metadata'];meta['schema']='MoonwakeTapeLayerContract/2';meta['assets']={}
meta['layout']['guide_short']=[-4.15,-1.10,0];meta['layout']['guide_short_right']=[4.15,-1.10,0];meta['layout']['head']=[0,-1.43,0]
meta['physicalDimensions']['head'].update({'coverY':[-1.90,-1.80],'contactPlaneY':-1.670})
meta['projection']['pixelsPerWorldUnit']=200
meta['angleConvention']={'positive':'world +Z right-handed radians; counterclockwise viewed from +Z','phaseZero':'authoring scene phase'}
meta['colorManagement']['alpha']='straight RGBA PNG; runtime premultiplies on decode'
meta['lighting']['worldColorLinear']=[.22,.22,.22];meta['lighting']['worldStrength']=.5
console=S['console_metadata'];console.pop('groups',None)
with open(os.path.join(OUT,'console-scene-contract.json'),'w') as f:json.dump(console,f,indent=2)
with open(os.path.join(OUT,'asset-contract.json'),'w') as f:json.dump(meta,f,indent=2)
S['setup_camera'](1760,1000,160,(0,0,-.55))
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT,'complete-scene.blend'))
scene.render.filepath=os.path.join(OUT,'complete-scene-beauty.png')
bpy.ops.render.render(write_still=True)
print('COMPLETE_SHARED_SCENE_READY',flush=True)
