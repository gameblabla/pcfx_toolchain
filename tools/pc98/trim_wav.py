"""trim.py IN OUT: drop lead silence, cut the tail once 1 s RMS stays under -45 dB, 1.5 s fade, 44.1k stereo."""
import array, math, sys, wave
w = wave.open(sys.argv[1]); r = w.getframerate()
d = array.array('h', w.readframes(w.getnframes()))
n = len(d) // 2
def db(a, b):
    seg = d[a*2:b*2:8]
    return 20*math.log10(max(1, (sum(x*x for x in seg)/max(1, len(seg)))**.5)/32768)
start = next(i for i in range(n) if abs(d[2*i]) > 16 or abs(d[2*i+1]) > 16)
win = r // 10
end = n
while end - r > start and db(end - r, end) < -45:
    end -= win
fade = int(1.5 * r)
out = d[start*2:end*2]
m = len(out) // 2
for i in range(max(0, m - fade), m):
    g = (m - i) / fade
    out[2*i] = int(out[2*i]*g); out[2*i+1] = int(out[2*i+1]*g)
o = wave.open(sys.argv[2], 'wb'); o.setnchannels(2); o.setsampwidth(2); o.setframerate(r); o.writeframes(out.tobytes())
print('%s %.1f s of %.1f' % (sys.argv[2].split('/')[-1].replace('.t.wav', ''), m / r, n / r))
