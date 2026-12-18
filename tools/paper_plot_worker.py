#!/usr/bin/env python3
"""Execute an existing plot in an isolated tree; protect historical inputs."""
import os
from pathlib import Path
import re
import runpy
import sys

root = Path.cwd().resolve()
name, script, *arguments = sys.argv[1:]
os.environ['MPLCONFIGDIR'] = str(root / '.matplotlib')
os.environ['MPLBACKEND'] = 'Agg'
sys.dont_write_bytecode = True
sys.path[:0] = [str(root / 'analysis'), str(root)]

# A drawing command may read symlinked logs, but must never write through them.
def audit(event, args):
    if event == 'open':
        path, mode, flags = args
        if isinstance(path, (str, bytes, os.PathLike)) and (
                (isinstance(mode, str) and any(c in mode for c in 'wax+')) or
                (isinstance(flags, int) and flags & (os.O_WRONLY | os.O_RDWR | os.O_CREAT | os.O_TRUNC))):
            resolved = Path(os.fsdecode(path)).resolve()
            try:
                resolved.relative_to(root)
            except ValueError:
                raise PermissionError(f'Plot attempted to write outside staging: {resolved}') from None
    elif event in ('subprocess.Popen', 'os.system'):
        raise PermissionError('The pure drawing worker cannot launch external commands')

# Font discovery can invoke fc-list; initialize matplotlib before installing the
# no-subprocess guard. All its cache files are in this new staging directory.
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
from matplotlib.text import Text
original = Text.set_text

def set_text(self, text):
    if isinstance(text, str):
        text = re.sub(r'\bMarshal\b', lambda _: name, text)
    return original(self, text)

Text.set_text = set_text
sys.addaudithook(audit)
sys.argv = [script, *arguments]
runpy.run_path(str(root / script), run_name='__main__')
