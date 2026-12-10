# Minimal cable command line client (docs/cli.md protocol), no imports from E:. Usage: cli_min.py COM22 words...
import sys, serial

def request(port, line):
    with serial.Serial(port, 115200, timeout=3) as s:
        b = line.encode()
        s.write(b'Dt' + len(b).to_bytes(2, 'big') + b)
        h = s.read(4)
        if len(h) < 4 or h[:2] != b'Dt':
            return f'no reply ({h!r})'
        n = int.from_bytes(h[2:4], 'big')
        return s.read(n).decode(errors='replace')

if __name__ == '__main__':
    print(request(sys.argv[1], ' '.join(sys.argv[2:])))
