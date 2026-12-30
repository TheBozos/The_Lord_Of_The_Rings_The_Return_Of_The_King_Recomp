"""Boot Return of the King in a PCSX2 of its own and press a pad script inside the game: no virtual pad, no focus taken,
sound muted. Captures its window every E seconds as pcsx2_rNNNNN.png (NNNNN: the pad reads so far, the script's count).

  python tools/pcsx2/pcsx2_run.py SCRIPT OUTDIR [--seconds S] [--every E] [--from-read N] [--dump FILE --dump-at N]

After Call_Of_Duty_World_At_War_Recomp's tools/pcsx2 (pcsx2_cheat_run.py, pcsx2_capture.py, pine.py); the pad is
VP2S_Recomp's pcsx2_pad_pnach.py (all The Bozos). ROTK_PCSX2_DATA is PCSX2's -datapath: DATA/PCSX2 with inis/PCSX2.ini (no pad bindings, EnablePINE,
PINESlot 28770, OutputMuted, EnableCheats), a BIOS and a card holding the port's save (ps2mc.py add).
--dump: the game's 32 MB of memory at a read, for the same questions asked of the port's --dump-ram.
"""
import argparse, ctypes, os, subprocess, sys, time
from ctypes import wintypes
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from pine import Pine

ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
READS = 0xc1010  # pcsx2_pad_pnach.py's count
PCSX2 = os.environ.get('PCSX2', os.path.join(os.environ.get('ProgramFiles', ''), 'PCSX2', 'pcsx2-qt.exe'))
user32, gdi32 = ctypes.windll.user32, ctypes.windll.gdi32


def window_of(pid):
    """PCSX2's largest visible titled window (restored without focus if minimized)."""
    found = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def cb(h, _):
        p = wintypes.DWORD()
        user32.GetWindowThreadProcessId(h, ctypes.byref(p))
        if p.value == pid and user32.IsWindowVisible(h) and user32.GetWindowTextLengthW(h) > 0:
            if user32.IsIconic(h):
                user32.ShowWindow(h, 4)  # SW_SHOWNOACTIVATE
            r = wintypes.RECT()
            user32.GetClientRect(h, ctypes.byref(r))
            found.append((r.right * r.bottom, h))
        return True

    user32.EnumWindows(cb, 0)
    found = [f for f in found if f[0] > 0]
    return max(found)[1] if found else None


def grab(h):
    r = wintypes.RECT()
    user32.GetClientRect(h, ctypes.byref(r))
    w, hh = r.right, r.bottom
    if w <= 0 or hh <= 0:
        return None
    hdc = user32.GetDC(h)
    mdc = gdi32.CreateCompatibleDC(hdc)
    bmp = gdi32.CreateCompatibleBitmap(hdc, w, hh)
    gdi32.SelectObject(mdc, bmp)
    user32.PrintWindow(h, mdc, 3)  # PW_CLIENTONLY | PW_RENDERFULLCONTENT

    class BMI(ctypes.Structure):
        _fields_ = [('biSize', wintypes.DWORD), ('biWidth', wintypes.LONG), ('biHeight', wintypes.LONG),
                    ('biPlanes', wintypes.WORD), ('biBitCount', wintypes.WORD), ('biCompression', wintypes.DWORD),
                    ('rest', wintypes.DWORD * 6)]

    bi = BMI()
    bi.biSize, bi.biWidth, bi.biHeight, bi.biPlanes, bi.biBitCount = 40, w, -hh, 1, 32
    buf = ctypes.create_string_buffer(w * hh * 4)
    gdi32.GetDIBits(mdc, bmp, 0, hh, buf, ctypes.byref(bi), 0)
    gdi32.DeleteObject(bmp)
    gdi32.DeleteDC(mdc)
    user32.ReleaseDC(h, hdc)
    return Image.frombuffer('RGBA', (w, hh), buf, 'raw', 'BGRA', 0, 1).convert('RGB')


def picture(im):
    """The game's 4:3 picture: between PCSX2's menu bar (21 px) and status bar (26 px), centred."""
    w, h = im.size
    y0, y1 = 21, h - 26
    ph = y1 - y0
    pw = min(w, ph * 4 // 3)
    x0 = (w - pw) // 2
    return im.crop((x0, y0, x0 + pw, y1)).resize((640, 480))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('script'); ap.add_argument('outdir')
    ap.add_argument('--seconds', type=float, default=90); ap.add_argument('--every', type=float, default=1)
    ap.add_argument('--from-read', type=int, default=0)
    ap.add_argument('--dump'); ap.add_argument('--dump-at', type=int, default=0)
    a = ap.parse_args()
    data = os.environ['ROTK_PCSX2_DATA']
    iso = os.environ.get('ROTK_ISO') or next(os.path.join(ROOT, f) for f in os.listdir(ROOT) if f.lower().endswith('.iso'))
    os.makedirs(a.outdir, exist_ok=True)
    pnach = subprocess.run([sys.executable, os.path.join(HERE, 'pcsx2_pad_pnach.py'), a.script, '--read', '0x23f0f8', '--api', 'pad2',
                            '--elf', os.path.join(ROOT, 'game', 'SLUS_207.70')], capture_output=True, text=True)
    if pnach.returncode:
        sys.exit(pnach.stderr)
    print(pnach.stderr.strip())
    with open(os.path.join(data, 'PCSX2', 'cheats', 'SLUS-20770_4CE187F6.pnach'), 'w', newline='\n') as f:
        f.write('\n'.join(l for l in pnach.stdout.splitlines() if l.startswith('patch=')) + '\n')
    show = subprocess.STARTUPINFO(); show.dwFlags = subprocess.STARTF_USESHOWWINDOW; show.wShowWindow = 4  # SW_SHOWNOACTIVATE
    proc = subprocess.Popen([PCSX2, '-datapath', data, '-batch', '-nofullscreen', '-fastboot', '--', iso], startupinfo=show)
    t0, pine, n = time.perf_counter(), None, 0
    try:
        while time.perf_counter() - t0 < a.seconds and proc.poll() is None:
            n += 1
            while time.perf_counter() < t0 + n * a.every:
                time.sleep(0.01)
            try:
                pine = pine or Pine(28770)
                reads = pine.read([(READS, 4)])[0]
            except Exception:
                pine, reads = None, -1
            if a.dump and pine and reads >= a.dump_at:
                pine.s.settimeout(30)
                open(a.dump, 'wb').write(pine.read_bytes(0, 32 << 20)); a.dump = None
                print('dumped at read', reads)
            if reads < a.from_read:
                continue
            h = window_of(proc.pid)
            im = grab(h) if h else None
            if im:
                picture(im).save(os.path.join(a.outdir, f'pcsx2_r{reads:05d}_t{int((time.perf_counter() - t0) * 10):04d}.png'))
    finally:
        if proc.poll() is None:
            proc.kill()


if __name__ == '__main__':
    main()
