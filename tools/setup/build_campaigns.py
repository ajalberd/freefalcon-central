"""Build versioned campaign overlays from a clean FF6d installation, never in place."""
import hashlib
import json
import shutil
import sys
import tempfile
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED

ROOT = Path(__file__).resolve().parents[2]
TOOLS = ROOT/'tools'
sys.path[:0] = [str(TOOLS/p) for p in ('campsim','campaign-editor','rail-mod')]
import make_escalation_mod as esc
import make_ally_mod as ally
import make_china_stage as stage
import make_f16_wave as wave
import make_china_war_mod as china
import make_rail_mod as rail
import install_train_class as trains
import add_rail_bridges as bridges
import saves

SAVE = Path('campaign/SAVE')
TRI = TOOLS/'campsim/tri'
RAIL = TOOLS/'rail-mod/korea'
BASE = ('save0.cam','save0.tri','Falcon4.AII')


def run(module, *args):
    old = sys.argv
    try:
        sys.argv = [module.__file__, *map(str, args)]
        module.main()
    finally:
        sys.argv = old


def digest(b):
    return hashlib.sha256(b).hexdigest().upper()


def generate(game, tmp, target):
    stock, work = tmp/'stock', tmp/'game'
    stock.mkdir()
    profiles = game/'Central Backups/Profiles'
    active = profiles/'active.json'
    originals = {}
    if active.exists():
        for item in json.loads(active.read_bytes())['Files']:
            originals[Path(item['Path'])] = item['Before']
    shutil.copyfile(game/'theater.lst',stock/'theater.lst')
    for rel in ('terrdata/theaterdefinition','terrdata/objects','campaign/SAVE','campaign/Korea2012'):
        for f in (game/rel).rglob('*'):
            if not f.is_file() or f.is_symlink() or f.suffix.lower() in ('.lod','.tex','.dxl','.dxh','.hdr','.dds','.bak'):
                continue
            if f.suffix.lower() in ('.cam','.tac') and f.name.lower() not in bridges.BASE_FILES:
                continue
            if f.parent != game/rel and f.parent.name.lower() != 'campaigndb':
                continue
            dest = stock/f.relative_to(game)
            dest.parent.mkdir(parents=True,exist_ok=True)
            key = f.relative_to(game)
            if key in originals:
                before = originals[key]
                if before is None:
                    continue
                if len(before)!=64 or not all(c in '0123456789ABCDEF' for c in before):
                    raise ValueError('Invalid backup digest')
                f = profiles/'originals'/before
                if digest(f.read_bytes()) != before:
                    raise ValueError(f'Invalid backup for {rel}')
            shutil.copyfile(f,dest)
    shutil.copytree(stock,work)
    esc.GAME = ally.GAME = stage.GAME = wave.GAME = china.GAME = str(work)
    esc.MOD = str(work/'MODS/Korea Escalation')
    china.MOD = str(work/'MODS/Korea China War')
    esc.GW = str(tmp)
    china.SAVE = str(work/SAVE)
    saves.SOURCES['ff6'].update(cam=str(work/SAVE/'save0.cam'),tables=str(work/SAVE/'CampaignDB'))
    shutil.copyfile(stock/SAVE/'save0.cam',tmp/'save0.cam')
    shutil.copyfile(TRI/'bothwr.tri',tmp/'bothwr.tri')
    esc.build(1, True)
    packages = {}

    def add(package, rel, payload):
        src = stock/rel
        data = src.read_bytes() if src.exists() else None
        if data == payload:
            return
        packages.setdefault(package,{})[Path(rel).as_posix()] = (data,payload)

    for name in BASE:
        add('Escalation',SAVE/name,(Path(esc.MOD)/SAVE/name).read_bytes())
    bridges.THEATERS = [p for p in bridges.THEATERS if (work/p).exists()]
    run(trains,'--gamedir',work)
    run(bridges,'--gamedir',work,'--rail',RAIL/'rail.json','--write')
    for folder in ['terrdata/objects','campaign/SAVE','campaign/Korea2012']:
        for src in (stock/folder).rglob('*'):
            if src.is_file():
                rel = src.relative_to(stock)
                add('RailStart' if rel == SAVE/'save0.cam' else 'Railways',rel,(work/rel).read_bytes())
    for name in ['rail.txt','rail.json']:
        add('Railways',Path('terrdata/korea')/name,(RAIL/name).read_bytes())
    settings = rail.CFG[rail.CFG.index('set g_bRailTrains'):].split('// Korea Escalation')[0]
    add('Railways','config/mods/CentralRail.cfg',settings.encode('ascii'))
    for name in BASE:
        shutil.copyfile(Path(esc.MOD)/SAVE/name,work/SAVE/name)
    # Rebuild against Escalation so its new campaign also retains the bridge entities.
    for rel in bridges.DB_DIRS:
        if (stock/rel).exists():
            for src in (stock/rel).iterdir():
                if src.is_file():
                    shutil.copyfile(src,work/rel/src.name)
    for folder in ('campaign/SAVE','campaign/Korea2012'):
        for name in bridges.BASE_FILES:
            if folder=='campaign/SAVE' and name=='save0.cam':
                continue
            src = stock/folder/name
            if src.exists():
                shutil.copyfile(src,work/folder/name)
    for p in work.rglob('teunits.lst'):
        shutil.copyfile(stock/p.relative_to(work),p)
    run(trains,'--gamedir',work)
    run(bridges,'--gamedir',work,'--rail',RAIL/'rail.json','--write')
    for name in BASE:
        add('RailWar',SAVE/name,(work/SAVE/name).read_bytes())
    output = ally.build('prc-border',str(tmp/'border'))
    shutil.copyfile(output,work/SAVE/'chnb.cam')
    run(stage,'chnb','chdd')
    run(wave)
    shutil.copyfile(TRI/'chn_appr2.tri',work/SAVE/'chn_appr2.tri')
    run(china)
    for name in BASE:
        add('ChinaWar',SAVE/name,(Path(china.MOD)/SAVE/name).read_bytes())
    add('ChinaWar','config/mods/Korea China War.cfg',china.CFG.encode('ascii'))
    recommended = rail.CFG[rail.CFG.index('set g_bAlertScramble'):]
    for pack in ['RailWar','Escalation','ChinaWar']:
        add(pack,'config/mods/CentralEscalation.cfg',recommended.encode('ascii'))
    add('Campaign','config/mods/CentralCampaign.cfg', (ROOT/'tools/setup/Campaign.cfg').read_bytes())
    target.mkdir(exist_ok=True,parents=True)
    with ZipFile(target/'Central-Campaigns.zip','w',ZIP_DEFLATED,compresslevel=9) as archive:
        archive.writestr("NOTICE.txt", "Korea railway data (c) OpenStreetMap contributors, ODbL 1.0. https://www.openstreetmap.org/copyright\n")
        manifest = {}
        for name, files in packages.items():
            print(name, len(files), list(files)[:6])
            manifest[name] = []
            for rel,(old,new) in sorted(files.items()):
                # XOR against the installed source. Most unchanged bytes become zeros.
                base = (old or b'')[:len(new)]
                delta = (int.from_bytes(new,'little') ^ int.from_bytes(base,'little')).to_bytes(len(new),'little')
                archive.writestr(name+'/'+rel,delta)
                manifest[name].append(dict(Path=rel,Before=digest(old) if old is not None else None,After=digest(new)))
        archive.writestr('packages.json', json.dumps(manifest,indent=2))


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='Central-packs-') as directory:
        generate(Path(sys.argv[1]).resolve(), Path(directory), ROOT/'build/v09')
