"""Lossless alpha cropping and clean material patch assembly for responsive skin images."""
from PIL import Image
from pathlib import Path
import json,hashlib,math
ROOT=Path(__file__).parent
contract=json.loads((ROOT/'console-assets-uncropped.json').read_text())
assets=contract['assets'];images={key:Image.open(ROOT/value['uncroppedFile']).convert('RGBA') for key,value in assets.items()}
boxes={key:image.getchannel('A').point(lambda p:255 if p>2 else 0).getbbox() for key,image in images.items()}
for kind in ('main','play','aux'):
 keys=['tape_key_front_'+kind+'_'+state for state in ('up','down')]
 bb=[boxes[key] for key in keys];union=(min(b[0] for b in bb),min(b[1] for b in bb),max(b[2] for b in bb),max(b[3] for b in bb))
 for key in keys:boxes[key]=union
for key,entry in assets.items():
 box=boxes[key];image=images[key].crop(box)
 for field in ('pivotPixels','faceCenterPixels','pointerPivotPixels'):
  if field in entry:entry[field]=[entry[field][0]-box[0],entry[field][1]-box[1]]
 entry['sourceCropPixels']=list(box);entry['pixelSize']=list(image.size);entry['visibleBounds']=[0,0,*image.size]
 entry.pop('uncroppedFile',None)
 if key=='tape_console_panel':
  # The left metal region contains no mounted controls. It provides the same
  # actual top/front/bottom shading without fixed control shadows in stretchable pixels.
  ppu=entry['exportPPU'];edge=math.ceil(.04*ppu)
  clean_left=round(.40*ppu);clean_right=round(1.20*ppu)
  clean=image.crop((clean_left,0,clean_right,image.height))
  result=Image.new('RGBA',(edge*2+clean.width,image.height))
  result.paste(image.crop((0,0,edge,image.height)),(0,0))
  result.paste(clean,(edge,0))
  result.paste(image.crop((image.width-edge,0,image.width,image.height)),(edge+clean.width,0))
  entry['materialPatch']={'sourceLogicalX':[40,120],'sourceCroppedPixelRect':[clean_left,0,clean_right,image.height],
    'leftRightPhysicalEdgesPixels':edge,'sameSceneSecondaryVisibility':True,'sourcePivotPixels':entry['pivotPixels']}
  image=result;entry['pixelSize']=list(image.size);entry['visibleBounds']=[0,0,*image.size]
  entry['pivotPixels']=[image.width*.5,image.height*.5]
  entry['sourceInsetsPixels']={'left':edge,'top':22,'right':edge,'bottom':22}
  entry['recommendedDestinationInsetsLogicalPixels']={'left':3,'top':1,'right':3,'bottom':3}
 elif key=='tape_control_bezel':
  entry['sourceInsetsPixels']={'left':15,'top':19,'right':15,'bottom':19}
  entry['recommendedDestinationInsetsLogicalPixels']={'left':4,'top':4,'right':4,'bottom':4}
 image.save(ROOT/entry['file'])
 entry['sha256']=hashlib.sha256((ROOT/entry['file']).read_bytes()).hexdigest()
 print(key,image.size,entry.get('faceCenterPixels'),flush=True)
(ROOT/'console-assets.json').write_text(json.dumps(contract,indent=2))
print('CONSOLE_CROP_READY',flush=True)
