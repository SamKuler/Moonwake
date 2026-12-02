"""Extract the continuous vertical console face below the deck's single front lip."""
import argparse,hashlib,json,math
from pathlib import Path
from PIL import Image,PngImagePlugin

parser=argparse.ArgumentParser()
parser.add_argument('--source',type=Path,required=True)
parser.add_argument('--contract',type=Path,required=True)
parser.add_argument('--output-dir',type=Path,default=Path(__file__).resolve().parent)
args=parser.parse_args();args.output_dir.mkdir(parents=True,exist_ok=True)
source_contract=json.loads(args.contract.read_text())
panel=source_contract['assets']['tape_console_panel'];deck=source_contract['assets']['tape_deck_lower']
angle=math.radians(source_contract['projection']['elevationDegrees']);sine=math.sin(angle);cosine=math.cos(angle)
source_ppu=panel['exportPPU']
back_y,front_y,top_z,round_radius=-2.57,-2.73,-.22,.018
top_cap_q=back_y*sine+top_z*cosine
vertical_start_q=front_y*sine+(top_z-round_radius)*cosine
crop_top=math.ceil((top_cap_q-vertical_start_q)*source_ppu)
with Image.open(args.source) as original:
    rgba=original.convert('RGBA');cropped=rgba.crop((0,crop_top,rgba.width,rgba.height))
    source_width,source_height=rgba.size
    pnginfo=PngImagePlugin.PngInfo()
    if 'srgb' in original.info:pnginfo.add(b'sRGB',bytes([original.info['srgb']]))
    options={'pnginfo':pnginfo,'compress_level':6}
    if 'icc_profile' in original.info:options['icc_profile']=original.info['icc_profile']
    destination=args.output_dir/'tape_console_body.png';cropped.save(destination,**options)
    with Image.open(destination) as saved:
        if saved.convert('RGBA').tobytes()!=cropped.tobytes():raise ValueError('PNG encoding changed the retained vertical-face pixels')
    size=list(cropped.size)

visible=deck['visibleBounds'];deck_ppu=deck['exportPPU']
deck_bottom_q=(deck['pivotPixels'][1]-visible[1]-visible[3])/deck_ppu
deck_visible_width_world=visible[2]/deck_ppu
support_front_y,support_top_z=-2.65,-.11
support_top_q=support_front_y*sine+support_top_z*cosine
overlap_world=support_top_q-deck_bottom_q
entry={
 'file':'tape_console_body.png','kind':'material-patch','pixelSize':size,'visibleBounds':[0,0,*size],
 'scalePolicy':'nine-slice','pivotPixels':[size[0]/2,size[1]/2],
 'sourceInsetsPixels':{'left':13,'top':0,'right':13,'bottom':22},
 'recommendedDestinationInsetsLogicalPixels':{'left':3,'top':0,'right':3,'bottom':3},
 'sourceAsset':'tape_console_panel.png','sourceCropPixels':[0,crop_top,source_width,source_height-crop_top],
 'sourceSha256':hashlib.sha256(args.source.read_bytes()).hexdigest(),
 'sha256':hashlib.sha256(destination.read_bytes()).hexdigest(),
 'materialPolicy':'Exact existing vertical-face pixels; no recolouring or relighting.',
 'joint':{'parent':'shared rack backing, painted below mechanism and controls',
          'singleVisibleEdge':'existing deck front lip',
          'deckVisibleBottomProjectionQ':deck_bottom_q,
          'deckVisibleWidthWorld':deck_visible_width_world,
          'supportFrontY':support_front_y,'supportTopZ':support_top_z,
          'overlapWorld':overlap_world,
          'overlapLogicalFormula':'panelWidthLogical * overlapWorld / deckVisibleWidthWorld',
          'referenceOverlapLogical':{str(w):overlap_world*w/deck_visible_width_world for w in [1004,1204,1564]},
          'overscanForTestedWidthsLogical':math.ceil(overlap_world*1564/deck_visible_width_world),
          'bodyBounds':'same x/width/bottom as the lower console; extend top upward by joint overlap',
          'controls':'retain all lower-console layout coordinates'}}
report={'schema':'MoonwakeConsoleJointCandidate/1','sourceTopCapAndBevelPixels':(top_cap_q-vertical_start_q)*source_ppu,
        'assets':{'tape_console_body':entry}}
(args.output_dir/'joint-body-contract.json').write_text(json.dumps(report,indent=2)+'\n')
print('JOINT_BODY_READY',destination,size,'crop',crop_top,'overlap',entry['joint']['referenceOverlapLogical'])
