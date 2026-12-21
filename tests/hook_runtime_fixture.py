"""Short-lived stand-ins for the game and companion, used by the Linux monitor test."""
import mmap
import os
from pathlib import Path
import shlex
import subprocess
import sys
import time


def child(image, seconds, marker):
    # Wine maps its PE executable into the process. Give the monitor equivalent
    # identity evidence, without starting Wine or loading any Windows code.
    with open(image, 'rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ):
        time.sleep(float(seconds))
        if marker:
            Path(marker).touch()


def launch(image, seconds, marker=''):
    return subprocess.Popen([image, __file__, 'child', image, str(seconds), marker],
                            executable=sys.executable)


if __name__ == '__main__':
    if sys.argv[1] == 'child':
        child(*sys.argv[2:])
    else:
        target, working = sys.argv[1:]
        expected = 'direct' if os.environ.get('NOVELTY_LUNAHOST') == 'direct' else 'compatibility'
        assert os.environ['NOVELTY_TEXT_PROVIDER'] == expected
        companion, = shlex.split(os.environ['PROTON_REMOTE_DEBUG_CMD'])
        a = launch(target, 1, Path(working) / 'exit')
        b = launch(companion, 7)
        a.wait()
        assert b.wait() == -9, 'the stalled companion outlived the watchdog'
