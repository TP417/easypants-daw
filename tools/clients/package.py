"""Build a portable, reproducible ChatGPT plug-in from the public skill, its guides and two manifests."""
import json
from pathlib import Path
import sys
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED

root = Path(__file__).resolve().parent
skill = 'skills/easypants/SKILL.md'
guides = tuple(sorted(p.relative_to(root).as_posix() for p in (root/'skills/easypants/references').glob('*.md')))
assets = ('plugin.json','mcp.json',skill,*guides)


def validate(path, version):
    with ZipFile(path) as z:
        if sorted(z.namelist()) != sorted(assets):
            raise ValueError('Unexpected plug-in assets')
        info = json.loads(z.read('plugin.json'))
        config = json.loads(z.read('mcp.json'))
        if (info['$schema'] != 'https://agent-plugins.org/schemas/1.0.0/plugin.schema.json' or
            info['name'] != 'easypants' or info['version'] != version or
            info['extensions']['com.openai']['requires_local_executor'] is not True):
            raise ValueError('Invalid portable manifest')
        if (config['$schema'] != 'https://agent-plugins.org/schemas/1.0.0/mcp.schema.json' or
            config['mcpServers'] != {'easypants': {
              'type':'stdio','command':'/Applications/Easypants.app/Contents/MacOS/EasypantsConnect','args':['--mcp']}}):
            raise ValueError('Unexpected launch configuration')
        for name in assets:
            if z.read(name) != (root/name).read_bytes() or b'/Users/' in z.read(name):
                raise ValueError('Plug-in is out of date or contains local paths')


if __name__ == '__main__':
    target = Path(sys.argv[1])
    with ZipFile(target,'w') as output:
        for item in assets:
            entry = ZipInfo(item)
            entry.compress_type = ZIP_DEFLATED
            entry.external_attr = 0o100644 << 16
            output.writestr(entry,(root/item).read_bytes())
    validate(target,sys.argv[2])
