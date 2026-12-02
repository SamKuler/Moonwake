"""Export continuous tape material fields from one authoring scene."""
import os,sys,runpy,math,json,struct,zlib,time
import bpy,numpy as np
from mathutils import Vector
ROOT=os.path.dirname(os.path.abspath(__file__))
OUT=os.path.join(ROOT,'shared-scene-v2');os.makedirs(OUT,exist_ok=True)
sys.argv.append('--skip-preview')
S=runpy.run_path(os.path.join(ROOT,'build_scene.py'))
scene=S['scene'];camera=scene.camera;groups=S['groups'];theta=math.radians(18)
scene.cycles.samples=40
entries={}
material_field_pass=False

def primary(objects):
    if material_field_pass and not groups.get('field_indirect_plate_proxy'):
        for side,x in [('left',-2.47),('right',2.47)]:
            S['cyl']('Phase-stable tape-field reflector '+side,(x,1.52,.85),2.13,.052,S['reelmetal'],'field_indirect_plate_proxy',.008,256)
    wanted=set(objects)
    for obj in scene.objects:
        if obj.type!='MESH':continue
        obj.visible_camera=obj in wanted
        obj.visible_diffuse=True;obj.visible_glossy=True;obj.visible_shadow=True;obj.visible_transmission=True
        if material_field_pass and obj.name.startswith('Upper precision circular reel plate'):
            obj.visible_shadow=False;obj.visible_diffuse=False;obj.visible_glossy=False;obj.visible_transmission=False
        if material_field_pass and obj.get('assetGroup')=='field_indirect_plate_proxy':
            # A circular secondary reflector keeps a stable metal environment.
            # Direct illumination reaches the tape independently of aperture phase.
            obj.visible_camera=False;obj.visible_shadow=False

def projected_bounds(objects):
    bpy.context.view_layer.update();deps=bpy.context.evaluated_depsgraph_get()
    pts=[o.matrix_world @ Vector(p) for src in objects for o in [src.evaluated_get(deps)] for p in o.bound_box]
    xs=[p.x for p in pts];qs=[p.y*math.sin(theta)+p.z*math.cos(theta) for p in pts]
    return [min(xs),min(qs),max(xs),max(qs)]

def read_pixels(path):
    image=bpy.data.images.load(path,check_existing=False);w,h=image.size[:]
    pixels=np.empty(w*h*4,dtype=np.float32);image.pixels.foreach_get(pixels)
    bpy.data.images.remove(image)
    return pixels.reshape(h,w,4)

def export(name,objects,anchor,ppu=200,extra=None):
    x0,q0,x1,q1=projected_bounds(objects)
    width=math.ceil((x1-x0)*ppu-1e-4)+32;height=math.ceil((q1-q0)*ppu-1e-4)+32
    cx=(x0+x1)/2;cq=(q0+q1)/2;target=(cx,cq*math.sin(theta),cq*math.cos(theta))
    S['setup_camera'](width,height,ppu,target);primary(objects)
    path=os.path.join(OUT,name+'.png');S['render'](path)
    rgba=read_pixels(path);yy,xx=np.where(rgba[:,:,3]>.005)
    aq=anchor[1]*math.sin(theta)+anchor[2]*math.cos(theta)
    entry={'file':name+'.png','kind':'projected-component','pixelSize':[width,height],'worldAnchor':anchor,
           'pivotPixels':[width/2+ppu*(anchor[0]-cx),height/2-ppu*(aq-cq)],'exportPPU':ppu,
           'visibleBounds':[int(xx.min()),int(height-1-yy.max()),int(xx.max()-xx.min()+1),int(yy.max()-yy.min()+1)],
           'worldProjectionBounds':[x0,q0,x1,q1],'scalePolicy':'uniform','alpha':'straight',
           'lightingPolicy':'all authoring-scene secondary geometry and lights retained; primary visibility selects this layer'}
    if extra:entry.update(extra)
    if material_field_pass:
        entry['movingApertureShadowPolicy']='perforated upper-flange secondary rays replaced by same-material solid circular reflectors without direct cast shadows; common lights and static scene retained'
    entries[name]=entry
    with open(os.path.join(OUT,'layer-assets.json'),'w') as f:json.dump(entries,f,indent=2)
    print('LAYER_READY',name,width,height,flush=True)
    return entry,rgba

def write_png(path,rgba):
    data=np.clip(np.rint(rgba*255),0,255).astype(np.uint8)
    h,w=data.shape[:2]
    def chunk(kind,payload):return struct.pack('>I',len(payload))+kind+payload+struct.pack('>I',zlib.crc32(kind+payload)&0xffffffff)
    raw=b''.join(b'\0'+row.tobytes() for row in data[::-1])
    with open(path,'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',w,h,8,6,0,0,0))+chunk(b'sRGB',b'\0')+chunk(b'IDAT',zlib.compress(raw,6))+chunk(b'IEND',b''))

def sample_world(rgba,entry,x,y,z):
    x=np.asarray(x);y=np.asarray(y);z=np.asarray(z)
    anchor=entry['worldAnchor'];pivot=entry['pivotPixels'];ppu=entry['exportPPU'];h,w=rgba.shape[:2]
    fx=pivot[0]+ppu*(x-anchor[0])-.5
    top_y=pivot[1]-ppu*((y-anchor[1])*math.sin(theta)+(z-anchor[2])*math.cos(theta))-.5
    fy=(h-1)-top_y
    ix=np.floor(fx).astype(int);iy=np.floor(fy).astype(int);tx=fx-ix;ty=fy-iy
    ix=np.clip(ix,0,w-2);iy=np.clip(iy,0,h-2)
    return rgba[iy,ix]*(1-tx)[...,None]*(1-ty)[...,None]+rgba[iy,ix+1]*tx[...,None]*(1-ty)[...,None]+rgba[iy+1,ix]*(1-tx)[...,None]*ty[...,None]+rgba[iy+1,ix+1]*tx[...,None]*ty[...,None]

material_field_pass=True
for side,progress,cx in [('left',0,-2.47),('right',1,2.47)]:
    S['make_transport'](progress)
    pack=[o for o in groups['reel_'+side] if o.name.startswith('Tape pack')]
    entry,rgba=export('tape_pack_top_'+side,pack,[cx,1.52,.68],320,{
        'kind':'projected-material-field','materialPlaneZ':.79,'coverageRadiusWorld':1.83,
        'use':'clip this fixed projected field to the instantaneous top ellipse; side pixels remain outside that clip'})
    u=np.linspace(-.999,.999,512);v=np.linspace(.015,.985,96)
    uu,vv=np.meshgrid(u,v)
    x=cx+1.83*uu;y=1.52-1.83*np.sqrt(1-uu*uu);z=.79-.22*vv
    pixels=sample_world(rgba,entry,x,y,z);pixels[:,:,3]=1
    name='tape_pack_side_'+side;write_png(os.path.join(OUT,name+'.png'),pixels[::-1])
    entries[name]={'file':name+'.png','kind':'cylinder-sidewall-UV','pixelSize':[512,96],
        'worldAnchor':[cx,1.52-1.83,.68],'pivotPixels':[256,48],'visibleBounds':[0,0,512,96],'sourceExportPPU':320,'scalePolicy':'UV-mapped',
        'u':'normal_x from -1 to +1','v':'image top z=0.79, image bottom z=0.57',
        'referenceRadiusWorld':1.83,'tapeTopZ':.79,'tapeBottomZ':.57,'heightScalePolicy':'fixed 0.22 world; radius changes horizontal/curved geometry only',
        'alpha':'opaque material field; runtime applies cylinder silhouette'}
    entries[name]['movingApertureShadowPolicy']=entry['movingApertureShadowPolicy']

S['make_transport'](.5)
for side in ['left','right']:
    objects=groups['tape_rear_'+side]
    entry,rgba=export('_rear-source-'+side,objects,[0,0,0],320)
    obj=objects[0];points=[obj.matrix_world @ vertex.co for vertex in obj.data.vertices]
    if side=='left':a,b=points[0],points[2]
    else:a,b=points[-4],points[-2]
    uu,vv=np.meshgrid(np.linspace(.03,.97,256),np.linspace(.015,.985,96))
    x=a.x+(b.x-a.x)*uu;y=a.y+(b.y-a.y)*uu;z=.79-.22*vv
    pixels=sample_world(rgba,entry,x,y,z);pixels[:,:,3]=1
    name='tape_rear_material_'+side;write_png(os.path.join(OUT,name+'.png'),pixels[::-1])
    entries[name]={'file':name+'.png','kind':'flat-ribbon-UV','pixelSize':[256,96],
        'worldAnchor':[(a.x+b.x)/2,(a.y+b.y)/2,.68],'pivotPixels':[128,48],'visibleBounds':[0,0,256,96],'sourceExportPPU':320,'scalePolicy':'UV-mapped',
        'u':'longitudinal fraction along representative rear straight run','v':'image top z=0.79, image bottom z=0.57',
        'tapeTopZ':.79,'tapeBottomZ':.57,'alpha':'opaque material field; runtime applies exact rear-run geometry'}
    entries[name]['movingApertureShadowPolicy']=entry['movingApertureShadowPolicy']
    entries.pop('_rear-source-'+side,None)
with open(os.path.join(OUT,'layer-assets.json'),'w') as f:json.dump(entries,f,indent=2)
print('TAPE_FIELDS_READY',flush=True)
