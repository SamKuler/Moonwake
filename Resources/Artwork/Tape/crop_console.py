"""Crop the control artwork while keeping pressed and released keys on the same canvas."""
from PIL import Image
from pathlib import Path
import json,hashlib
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
 if key=='tape_control_bezel':
  entry['sourceInsetsPixels']={'left':15,'top':19,'right':15,'bottom':19}
  entry['recommendedDestinationInsetsLogicalPixels']={'left':4,'top':4,'right':4,'bottom':4}
 image.save(ROOT/entry['file'])
 entry['sha256']=hashlib.sha256((ROOT/entry['file']).read_bytes()).hexdigest()
 print(key,image.size,entry.get('faceCenterPixels'),flush=True)
(ROOT/'console-assets.json').write_text(json.dumps(contract,indent=2))
print('CONSOLE_CROP_READY',flush=True)
