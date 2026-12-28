"""Integration test using the installed toolkit and a fresh project, no BIOS."""
import re
import subprocess
import tempfile
from pathlib import Path

from pcfx_master import check, parse_cue, user_data

ROOT = Path(__file__).resolve().parents[2]


def test_mixed():
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp) / 'demo'
        subprocess.run([ROOT / 'scripts/new-project.sh', 'demo', project], check=True)
        payload = bytes(range(251)) * 17000
        (project / 'payload.dat').write_bytes(payload)

        def build(mode, *args):
            subprocess.run(['make', '-s', 'cd', 'APPEND=payload.dat', *args],
                           cwd=project, check=True)
            tracks, catalog = parse_cue(next(project.glob('*.cue')))
            assert not check(tracks, catalog, quiet=True)
            assert [t.mode for t in tracks] == ['AUDIO', mode, 'AUDIO', 'AUDIO']
            assert [t.indexes[1] for t in tracks] == [0, 150, 150, 0]
            lead, data = tracks[:2]
            header = (project / 'build/lbas.h').read_text()
            lba = int(re.search(r'#define BINARY_LBA_PAYLOAD_DAT (\d+)', header)[1])
            body = user_data(data, data.file.read_bytes())
            start = (lba - lead.end) * 2048
            assert body[start:start + len(payload)] == payload
            assert body[-300 * 2048:] == bytes(300 * 2048)
            return lead.file.read_bytes(), lba, body

        default = build('MODE1/2352')
        assert build('MODE1/2048', 'MODE1=1') == default
        other = build('MODE1/2352', 'TRACK1_WAV=' + str(ROOT / 'tools/disc/music/01.wav'))
        assert other[0] != default[0]
        assert other[1] - default[1] == (len(other[0]) - len(default[0])) // 2352
        assert build('MODE1/2352') == default


if __name__ == '__main__':
    test_mixed()
