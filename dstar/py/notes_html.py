"""The illustrated D-STAR write-up for the ai repo (OpenDM32/notes/dstar.html): diagrams as inline SVG, charts from
the measurements (matplotlib, PNG inlined), one self-contained file.

  python dstar/py/notes_html.py OUT.html STYLE.css

STYLE.css: the <style> block of the other notes (ysf.html), so they look alike. Reads dstar/data: cap/hs2.raw (the
eye), en_GB_ours.raw / en_GB_mbelib.raw (vocoder/py/dstar_check.py), weak*.txt (dstar/py/weak.py).
"""
import base64
import glob
import io
import os
import sys

import numpy as np
import matplotlib

matplotlib.use('Agg')
import matplotlib.pyplot as plt  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(HERE, '..', 'data')
sys.path.insert(0, HERE)
import gmsk8k  # noqa: E402

plt.rcParams['font.sans-serif'] = ['Microsoft YaHei', 'SimHei', 'DejaVu Sans']
plt.rcParams['axes.unicode_minus'] = False
BLUE, ORANGE, GREEN, RED, GREY = '#2f6db5', '#c7861a', '#2f8a4a', '#c8382f', '#8a93a6'


def png(fig):
    b = io.BytesIO()
    fig.savefig(b, format='png', dpi=110, bbox_inches='tight', facecolor='white')
    plt.close(fig)
    return ('<img alt="" src="data:image/png;base64,%s" style="max-width:100%%;height:auto;border:1px solid '
            'var(--line);border-radius:6px">' % base64.b64encode(b.getvalue()).decode())


# ---- charts from the measurements ----

def eye_chart():
    """hs2.raw (the hotspot, -87 dBm) as the firmware sees it: x3 to 24 kHz, 5 samples a bit, at the bit centres the
    demodulator chose"""
    x = np.fromfile(os.path.join(DATA, 'cap', 'hs2.raw'), dtype='<i2')
    y = np.array(gmsk8k.upsample(x), dtype=float)
    d = gmsk8k.Demod()
    d.run([int(v) for v in y])
    centres = [n for _, n in d.bits]
    fig, (a1, a2) = plt.subplots(1, 2, figsize=(11, 3.0), gridspec_kw={'width_ratios': [2.2, 1]})
    t = np.arange(len(x)) / 8.0
    a1.plot(t, x, color=BLUE, lw=0.5)
    a1.set_xlim(200, 260)
    a1.set_xlabel('ms')
    a1.set_title('鉴频器录音（8 kHz）：前导 1010… → 帧同步 → 帧头', fontsize=10)
    for c in centres[:600]:
        if 4 <= c < len(y) - 6:
            seg = y[c - 5:c + 6]
            a2.plot(np.arange(-5, 6) / 5.0, seg, color=BLUE, alpha=0.04)
    a2.axvline(0, color=RED, lw=1)
    a2.set_xlabel('比特（0 = 判决点）')
    a2.set_title('眼图：24 kHz，600 比特', fontsize=10)
    a2.set_yticks([])
    return png(fig)


def vocoder_chart():
    """per-frame energy: ours vs mbelib on ircDDBGateway's en_GB announcements"""
    a = np.fromfile(os.path.join(DATA, 'en_GB_ours.raw'), dtype='<i2').astype(float)
    b = np.fromfile(os.path.join(DATA, 'en_GB_mbelib.raw'), dtype='<i2').astype(float)
    db = lambda v: 10 * np.log10(np.mean(v[:len(v) // 160 * 160].reshape(-1, 160) ** 2, axis=1) + 1)
    fa, fb = db(a), db(b)
    fig, ax = plt.subplots(figsize=(11, 2.6))
    n = np.arange(400) * 0.02
    ax.plot(n, fb[:400], color=GREY, lw=1, label='mbelib（×7）')
    ax.plot(n, fa[:400] + (np.mean(fb[fb > fb.max() - 40]) - np.mean(fa[fb > fb.max() - 40])), color=BLUE, lw=1,
            label='我们（平移到同一电平）')
    ax.set_xlabel('s（en_GB 播报的前 8 秒：A、B、C …）')
    ax.set_ylabel('每帧能量 dB')
    ax.legend(fontsize=9, loc='lower right')
    ax.set_title('每帧能量相关 %.3f（2444 帧）' % np.corrcoef(fa, fb)[0, 1], fontsize=10)
    return png(fig)


def weak_rows():
    rows = []
    for path in sorted(glob.glob(os.path.join(DATA, 'weak*.txt'))):
        for line in open(path, encoding='utf-8', errors='replace'):
            p = line.split()
            if len(p) >= 7 and p[0].isdigit() and p[1].lstrip('-').isdigit():
                played, sent = (int(v) for v in p[4].split('/'))
                errs, bits = (int(v) for v in p[6].split('/'))
                golay = float(p[5]) if p[5] != 'nan' else float('nan')
                rows.append((int(p[0]), int(p[1]), int(p[2]), int(p[3]), played, sent, golay, errs, bits))
    return rows


def weak_chart(rows):
    by = {}
    for r in rows:
        by.setdefault(r[1], []).append(r)
    lv = sorted(by)
    fig, (a1, a2) = plt.subplots(1, 2, figsize=(11, 3.0))
    a1.plot(lv, [100.0 * np.mean([r[4] / r[5] for r in by[v]]) for v in lv], 'o-', color=BLUE)
    a1.set_xlabel('电台读数 dBm')
    a1.set_ylabel('放音帧 / 发送帧 %')
    a1.set_ylim(-5, 105)
    ber = [(v, 100.0 * np.mean([r[6] for r in by[v] if r[4]])) for v in lv if any(r[4] for r in by[v])]
    ended = {v: [r for r in by[v] if r[3]] for v in lv}  # the last 64 frames are the call's only if it ended
    exact = [(v, 100.0 * sum(r[7] for r in ended[v]) / max(1, sum(r[8] for r in ended[v]))) for v in lv
             if sum(r[8] for r in ended[v])]
    a2.semilogy([v for v, _ in ber], [max(b, 1e-3) for _, b in ber], 'o-', color=ORANGE, label='Golay 纠错 / 比特')
    a2.semilogy([v for v, _ in exact], [max(b, 1e-3) for _, b in exact], 's--', color=GREEN,
                label='最后 64 帧对文件的误码')
    a2.set_xlabel('电台读数 dBm')
    a2.set_ylabel('%')
    a2.legend(fontsize=9)
    return png(fig)


def crossings_chart():
    """zero crossings against the ideal 4800 Hz grid: the hotspot's D-STAR (hs2) and ours (own2, COM23 -> COM22)"""
    from scipy import signal as sg
    fig, axes = plt.subplots(2, 1, figsize=(11, 4.2), sharex=True)
    for ax, (name, title, col) in zip(axes, [('hs2', '热点（MMDVM，高斯成形）', GREEN),
                                             ('own2', '我们（芯片四电平 FIFO 只用 ±3，升余弦成形）', BLUE)]):
        x = np.fromfile(os.path.join(DATA, 'cap', name + '.raw'), dtype='<i2').astype(float)
        fs = 48000
        y = sg.resample_poly(x, 6, 1)
        y = sg.filtfilt(sg.firwin(101, 2400, fs=fs), 1, y)
        y -= np.convolve(y, np.ones(4801) / 4801, 'same')
        s = np.sign(y)
        idx = np.where(s[:-1] * s[1:] < 0)[0]
        t = (idx + y[idx] / (y[idx] - y[idx + 1])) / fs
        ph = (t * 4800) % 1.0
        m = np.angle(np.mean(np.exp(2j * np.pi * ph))) / (2 * np.pi) % 1
        r = ((ph - m + 0.5) % 1) - 0.5
        keep = (t > 0.3) & (t < 1.45)
        ax.plot(t[keep] * 1000, r[keep], '.', ms=2, color=col)
        ax.set_ylim(-0.5, 0.5)
        ax.set_ylabel('比特')
        ax.set_title('%s：过零点 − 理想 4800 Hz 时钟，标准差 %.3f 比特' % (title, np.std(r[keep])), fontsize=10)
    axes[1].set_xlabel('ms（没有每 30 ms 一次的跳变：FIFO 的块交接不是原因）')
    fig.tight_layout()
    return png(fig)


def delay_chart():
    """where the 296 ms go (one run, COM23 -> COM22, lead 64 bits: the delay logs' events), and the modes compared"""
    parts = [(37, '开射频', GREY), (16, '前导+同步', ORANGE), (137.5, '帧头在空中 137.5 ms（协议决定）', RED),
             (14.5, '解出帧头', GREY), (17, '第 1 帧', BLUE), (50, '攒 2 帧 + 40 ms', GREEN), (21, '出声', GREY)]
    fig, (a1, a2) = plt.subplots(2, 1, figsize=(11, 3.6), gridspec_kw={'height_ratios': [1, 1.4]})
    x = 0
    for i, (w, label, col) in enumerate(parts):
        a1.barh([0], [w], left=[x], color=col, alpha=0.85, edgecolor='white')
        a1.text(x + w / 2, -0.62 if i % 2 else 0.62, label, ha='center', va='center', fontsize=8)
        x += w
    a1.set_xlim(0, 310)
    a1.set_ylim(-1, 1)
    a1.set_yticks([])
    a1.set_xlabel('ms，按 PTT 起（一次测量：296 ms）')
    modes = ['DMR', 'M17', 'P25', 'YSF', 'NXDN', 'D-STAR 前导 160', 'D-STAR 前导 64']
    vals = [225, 225, 228, 280, 295, 318, 296]
    cols = [GREY] * 5 + [RED, BLUE]
    a2.barh(modes, vals, color=cols)
    for k, v in enumerate(vals):
        a2.text(v + 3, k, str(v), va='center', fontsize=8)
    a2.set_xlim(0, 360)
    a2.set_xlabel('按 PTT → 对方出声 ms')
    fig.tight_layout()
    return png(fig)


# ---- diagrams (SVG) ----

SVG_FRAME = '''<svg viewBox="0 0 900 200" role="img" aria-label="D-STAR 一次通话">
<text x="10" y="20" class="tm">一次通话（4800 bit/s，GMSK，每字节低位先发）</text>
<rect x="10" y="30" width="70" height="44" class="lst"/><text x="45" y="57" class="tws" text-anchor="middle">前导 64</text>
<rect x="80" y="30" width="40" height="44" class="hdr"/><text x="100" y="57" class="tws" text-anchor="middle">同步</text>
<rect x="120" y="30" width="250" height="44" class="csbk"/><text x="245" y="57" class="tw" text-anchor="middle">帧头 660 比特（137.5 ms）</text>
<rect x="370" y="30" width="96" height="44" class="blk"/><text x="418" y="50" class="tws" text-anchor="middle">帧 0</text><text x="418" y="66" class="tws" text-anchor="middle">+数据同步</text>
<rect x="466" y="30" width="96" height="44" class="blk" opacity="0.85"/><text x="514" y="57" class="tws" text-anchor="middle">帧 1</text>
<rect x="562" y="30" width="96" height="44" class="blk" opacity="0.85"/><text x="610" y="57" class="tws" text-anchor="middle">帧 2 …</text>
<rect x="658" y="30" width="130" height="44" class="blk" opacity="0.7"/><text x="723" y="57" class="tws" text-anchor="middle">… 帧 20、帧 0 …</text>
<rect x="788" y="30" width="100" height="44" class="lst"/><text x="838" y="57" class="tws" text-anchor="middle">结束 48</text>
<path d="M466 76 L380 120 M562 76 L880 120" class="dash"/>
<rect x="380" y="122" width="360" height="34" class="hdr"/><text x="560" y="144" class="tw" text-anchor="middle">AMBE 72 比特</text>
<rect x="740" y="122" width="140" height="34" class="csbk"/><text x="810" y="144" class="tw" text-anchor="middle">慢速数据 24</text>
<text x="380" y="176" class="tm">每帧 20 ms = 96 比特；21 帧一个超帧（420 ms），帧 0 带同步 55 2D 16</text>
<text x="380" y="194" class="tm">慢速数据与 70 4F 93 异或；两帧 6 字节，首字节迷你头（4x 短消息、5x 帧头）</text>
</svg>'''

SVG_HEADER = '''<svg viewBox="0 0 900 140" role="img" aria-label="帧头编码链">
<rect x="10" y="30" width="140" height="50" rx="6" class="box"/><text x="80" y="52" text-anchor="middle" class="t">41 字节</text><text x="80" y="70" text-anchor="middle" class="tm">标志 RPT2 RPT1 YOUR MY</text>
<rect x="180" y="30" width="130" height="50" rx="6" class="box"/><text x="245" y="52" text-anchor="middle" class="t">P_FCS</text><text x="245" y="70" text-anchor="middle" class="tm">X.25 CRC（反射）</text>
<rect x="340" y="30" width="150" height="50" rx="6" class="box"/><text x="415" y="52" text-anchor="middle" class="t">卷积码 1/2 K=3</text><text x="415" y="70" text-anchor="middle" class="tm">1+D+D² / 1+D²，+2 尾</text>
<rect x="520" y="30" width="150" height="50" rx="6" class="box"/><text x="595" y="52" text-anchor="middle" class="t">24 行交织</text><text x="595" y="70" text-anchor="middle" class="tm">第 k 比特 → 行 k%24</text>
<rect x="700" y="30" width="180" height="50" rx="6" class="box"/><text x="790" y="52" text-anchor="middle" class="t">扰码 x⁷+x⁴+1</text><text x="790" y="70" text-anchor="middle" class="tm">全 1 起 → 660 比特</text>
<path d="M150 55 H176 M310 55 H336 M490 55 H516 M670 55 H696" class="ln"/>
<text x="10" y="110" class="tm">规范文字里写“生成多项式 0x8408”是笔误（那是 CRC 的）；以第 84 页的框图为准。扰码器的前 24 比特正好是慢速数据的 70 4F 93——</text>
<text x="10" y="128" class="tm">这一点让我确认了扰码器和“低位先发”的理解；MMDVM 自己编码的帧头被我们解出 0 错，确认了其余部分。</text>
</svg>'''

SVG_DEMOD = '''<svg viewBox="0 0 900 210" role="img" aria-label="5 相位判决">
<text x="10" y="20" class="tm">8 kHz × 3 = 24 kHz：每比特正好 5 个采样。采样 n 的正负号进寄存器 n % 5</text>
<g transform="translate(10,32)">
<rect x="0" y="0" width="60" height="26" class="lst"/><text x="30" y="18" class="tws" text-anchor="middle">相位 0</text>
<rect x="0" y="30" width="60" height="26" class="lst"/><text x="30" y="48" class="tws" text-anchor="middle">相位 1</text>
<rect x="0" y="60" width="60" height="26" class="hdr"/><text x="30" y="78" class="tws" text-anchor="middle">相位 2</text>
<rect x="0" y="90" width="60" height="26" class="lst"/><text x="30" y="108" class="tws" text-anchor="middle">相位 3</text>
<rect x="0" y="120" width="60" height="26" class="lst"/><text x="30" y="138" class="tws" text-anchor="middle">相位 4</text>
<rect x="70" y="0" width="300" height="26" class="blk" opacity="0.5"/><text x="220" y="18" class="tws" text-anchor="middle">24 比特 … 同步? 错 ≤ 2</text>
<rect x="70" y="30" width="300" height="26" class="blk"/><text x="220" y="48" class="tws" text-anchor="middle">匹配</text>
<rect x="70" y="60" width="300" height="26" class="blk"/><text x="220" y="78" class="tws" text-anchor="middle">匹配 ← 中间：比特中心</text>
<rect x="70" y="90" width="300" height="26" class="blk"/><text x="220" y="108" class="tws" text-anchor="middle">匹配</text>
<rect x="70" y="120" width="300" height="26" class="blk" opacity="0.5"/><text x="220" y="138" class="tws" text-anchor="middle">不匹配</text>
</g>
<text x="420" y="60" class="t">找到同步后再看 5 个采样，</text>
<text x="420" y="82" class="t">取连续匹配那段的中间相位；</text>
<text x="420" y="110" class="t">之后每 5 个采样判一个比特，</text>
<text x="420" y="132" class="t">每个同步（420 ms 一个）再对中。</text>
<text x="420" y="168" class="tm">不做连续定时跟踪：两边晶振差几 ppm，420 ms 漂不到 1 µs，</text>
<text x="420" y="186" class="tm">而一个比特 208 µs。整数运算，和 Python 模型逐比特相同。</text>
</svg>'''

SVG_PIPE = '''<svg viewBox="0 0 900 140" role="img" aria-label="固件里的接收">
<rect x="10" y="30" width="140" height="56" rx="6" class="box"/><text x="80" y="54" class="t" text-anchor="middle">鉴频器录音</text><text x="80" y="72" class="tm" text-anchor="middle">8 kHz，32 ms 一块</text>
<rect x="175" y="30" width="160" height="56" rx="6" class="box"/><text x="255" y="54" class="t" text-anchor="middle">dstar_demod.c</text><text x="255" y="72" class="tm" text-anchor="middle">GMSK → 比特</text>
<rect x="360" y="30" width="170" height="56" rx="6" class="box"/><text x="445" y="54" class="t" text-anchor="middle">dstar_core.c</text><text x="445" y="72" class="tm" text-anchor="middle">帧头 / 语音帧 / 慢速数据</text>
<rect x="555" y="30" width="160" height="56" rx="6" class="box"/><text x="635" y="54" class="t" text-anchor="middle">dstar_radio.c</text><text x="635" y="72" class="tm" text-anchor="middle">通话、呼号、短消息</text>
<rect x="740" y="30" width="150" height="56" rx="6" class="box"/><text x="815" y="54" class="t" text-anchor="middle">AMBE 2400 解码</text><text x="815" y="72" class="tm" text-anchor="middle">voice_play → 扬声器</text>
<path d="M150 58 H171 M335 58 H356 M530 58 H551 M715 58 H736" class="lns"/>
<text x="10" y="118" class="tm">和 YSF、M17、NXDN 同一套软件接收框架（afrx.c）；状态 5.8 KB，放在 AMBE overlay 后面。声码器在子模块里新加 D-STAR 解码，</text>
<text x="10" y="134" class="tm">帧的纠错、谱幅度解码、合成和 DMR 的 AMBE+2 共用；DMR 的编解码结果逐字节不变。</text>
</svg>'''


SVG_TX = '''<svg viewBox="0 0 900 200" role="img" aria-label="固件里的发射">
<rect x="10" y="30" width="130" height="56" rx="6" class="box"/><text x="75" y="54" class="t" text-anchor="middle">麦克风</text><text x="75" y="72" class="tm" text-anchor="middle">20 ms 一帧</text>
<rect x="160" y="30" width="170" height="56" rx="6" class="box"/><text x="245" y="54" class="t" text-anchor="middle">AMBE 2400 编码</text><text x="245" y="72" class="tm" text-anchor="middle">我们的编码器，静音发标准帧</text>
<rect x="350" y="30" width="170" height="56" rx="6" class="box"/><text x="435" y="54" class="t" text-anchor="middle">dstar_core.c 组帧</text><text x="435" y="72" class="tm" text-anchor="middle">前导、帧头、慢速数据、结束码</text>
<rect x="540" y="30" width="170" height="56" rx="6" class="box"/><text x="625" y="54" class="t" text-anchor="middle">P25 物理层 FIFO</text><text x="625" y="72" class="tm" text-anchor="middle">1 → +3，0 → −3</text>
<rect x="730" y="30" width="160" height="56" rx="6" class="box"/><text x="810" y="54" class="t" text-anchor="middle">HR_C7000 调制</text><text x="810" y="72" class="tm" text-anchor="middle">±1.2 kHz（683/1024）</text>
<path d="M140 58 H156 M330 58 H346 M520 58 H536 M710 58 H726" class="lng"/>
<text x="10" y="120" class="tm">还没有“纯软件发射”（自己生成调制波形）：符号由我们算，成形和调制由芯片做。二进制 GMSK 就用四电平 FIFO 的两个外侧电平，</text>
<text x="10" y="138" class="tm">芯片的成形是 P25 的升余弦（不是 D-STAR 的高斯）。前导 160 比特（33 ms）；规范的 64、甚至 32 比特热点也能收到帧头。</text>
<text x="10" y="166" class="tm">帧头的 RPT1 / RPT2 / YOUR / MY2 来自写频数据里的 D-STAR 设置块（CPS 写）和信道的“经中继”标志。</text>
</svg>'''

SVG_C1 = '''<svg viewBox="0 0 900 170" role="img" aria-label="C1 的校验位">
<text x="10" y="20" class="tm">一帧 72 比特（解交织后）：C0 24 · C1 23 · C2 11 · C3 14 —— mbelib 和 dsd 都这样分</text>
<rect x="10" y="30" width="240" height="34" class="hdr"/><text x="130" y="52" class="tw" text-anchor="middle">C0：Golay(23,12) + 偶校验</text>
<rect x="250" y="30" width="230" height="34" class="csbk"/><text x="365" y="52" class="tw" text-anchor="middle">C1：Golay(23,12) ⊕ PN</text>
<rect x="480" y="30" width="20" height="34" fill="#c8382f"/>
<rect x="500" y="30" width="100" height="34" class="lst"/><text x="550" y="52" class="tw" text-anchor="middle">C2 其余 10</text>
<rect x="600" y="30" width="140" height="34" class="lst"/><text x="670" y="52" class="tw" text-anchor="middle">C3 14</text>
<path d="M490 66 V92" class="ln"/>
<text x="10" y="110" class="tm">红色这一位（fr[2][10]，mbelib 的“第 24 位，不用”）其实是 C1 的第 24 位：C1 那 23 位（扰码前）的偶校验，再异或 PN 的第 24 位。</text>
<text x="10" y="130" class="tm">ircDDBGateway 的 2444 个真实帧全部符合。MMDVMHost 把 C1 当 Golay(24,12) 检查（regenerateDStar），我们填 0 时约一半的帧</text>
<text x="10" y="150" class="tm">这一位不对：每帧 0 或 1 个错、从不出现 2 个 —— 正是这个特征指向了一个固定的比特，而不是信道噪声。</text>
</svg>'''

SVG_CFG = '''<svg viewBox="0 0 900 150" role="img" aria-label="配置">
<rect x="10" y="30" width="200" height="60" rx="6" class="box"/><text x="110" y="54" class="t" text-anchor="middle">CPS「常规」D-STAR</text><text x="110" y="74" class="tm" text-anchor="middle">中继呼号、模块、MY2、YOUR、短消息</text>
<rect x="240" y="30" width="200" height="60" rx="6" class="box"/><text x="340" y="54" class="t" text-anchor="middle">自定义数据块 0x4454000A</text><text x="340" y="74" class="tm" text-anchor="middle">48 字节，只在改过时写</text>
<rect x="470" y="30" width="200" height="60" rx="6" class="box"/><text x="570" y="54" class="t" text-anchor="middle">信道：经中继 / 热点</text><text x="570" y="74" class="tm" text-anchor="middle">色码字节 bit 0，标记 0xB1</text>
<rect x="700" y="30" width="190" height="60" rx="6" class="box"/><text x="795" y="54" class="t" text-anchor="middle">发射的帧头</text><text x="795" y="74" class="tm" text-anchor="middle">RPT1 VA3BPF B，RPT2 …G</text>
<path d="M210 60 H236 M440 60 H466 M670 60 H696" class="lns"/>
<text x="10" y="120" class="tm">信道结构 56 字节放不下 8 字符的呼号：中继放全局设置，信道只占 1 个标志位（电台信道详情的 RPT 行也能切换）。</text>
<text x="10" y="138" class="tm">YOUR 只在 CPS 里设（用户决定不要电台上的字母输入界面）；标记用 0xB1 而不是 YSF 的 0xB0：YSF 留下的 DG-ID 1 不会被当成经中继。</text>
</svg>'''


def section(title, body):
    return '<section><h2>%s</h2>%s</section>\n' % (title, body)


def table(head, rows):
    h = ''.join('<th>%s</th>' % c for c in head)
    r = ''.join('<tr>%s</tr>' % ''.join('<td>%s</td>' % c for c in row) for row in rows)
    return '<div class="tbl"><table><tr>%s</tr>%s</table></div>' % (h, r)


def main():
    out, style_path = sys.argv[1], sys.argv[2]
    style = open(style_path, encoding='utf-8').read()
    rows = weak_rows()
    p = []
    p.append('<header><h1>D-STAR：原理和 OpenDMR 的收发实现</h1><p class="lede">2026-12-03 · OpenDMR 分支 '
             '<code>feature/dstar</code>（1880fbc 接收、912d3c6 发射、d392520 配置）、声码器子模块 <code>feature/dstar</code>'
             '（f73669b、70e99dd）、CPS <code>feature/dstar</code>（20d534c）· 依据 JARL 公开的 D-STAR 标准 STD 7.0 自己实现</p>'
             '</header>')
    p.append(section('一、D-STAR 是什么', '''<p>D-STAR 是日本 JARL 2001 年定的业余数字标准，主要是 ICOM 的电台在用。和 DMR、P25、NXDN、YSF
不同，它<b>不是四电平 FSK，而是二进制 GMSK</b>（4800 bit/s，BT 0.5，频偏约 ±1.2 kHz）；声码器是<b>更早的 AMBE 3600x2400</b>
（不是 DMR 的 AMBE+2），寻址用<b>呼号</b>（MY、YOUR、两个中继），中继和网关路由都靠帧头里的呼号。</p>
<p class="key">对我们的意思：解调器要新写（二电平、两个同步字）；声码器要新加一套参数解码和码表；帧头是卷积码 + 交织 + 扰码。
好在纠错、谱幅度解码、合成可以和 AMBE+2 共用。</p>'''))
    p.append(section('二、帧', '<div class="fig">%s</div><p class="cap">图 1　没有时隙、没有每帧的帧头信息；呼号只在开头的帧头里，'
                     '中途加入只能靠慢速数据里重发的帧头。</p>' % SVG_FRAME))
    p.append(section('三、帧头', '<div class="fig">%s</div>' % SVG_HEADER))
    p.append(section('四、声码器：AMBE 3600x2400', '''<p>每帧同样 72 比特：C0 Golay(24,12)、C1 Golay(23,12) 加 PN 扰码、C2 11 比特、
C3 14 比特，得到 49 比特参数——这一层和 DMR 完全一样，只是 72 比特的顺序不同（D-STAR 空中字节低位先发，再按 dsd 的 dW/dX）。
不同的是参数：基音 7 比特用公式算、清浊音 4 比特（4 个频带）、增益 6 比特 64 级、PRBA 和 HOC 码表都不一样（mbelib 的 AmbePlus*）。</p>
<ul><li><b>没有标准答案</b>：DVSI 公开的测试包里 7 个 72 比特的速率按 D-STAR 解都不对（Golay 每帧约 1.5 个错，像随机数），
D-STAR 的速率不在里面。真实数据来自热点上 ircDDBGateway 的语音播报文件 <code>en_GB.ambe</code>：低位先发 + dW/dX，2444 帧 0 个 Golay 错。</li>
<li>只能和 mbelib 对照（图 2）；电平只能靠耳朵——用户听过，可以。</li></ul>''' + vocoder_chart() +
        '<p class="cap">图 2　同一段播报，我们的定点解码器和 mbelib 的每帧能量。</p>'))
    p.append(section('五、解调器', '<div class="fig">%s</div>' % SVG_DEMOD + eye_chart() +
                     '<p class="cap">图 3　热点的 D-STAR（−87 dBm）：8 kHz 录音每比特只有 1.67 个采样，插值到 24 kHz 后眼图很开。</p>'
                     '<p>为什么不用 YSF 用的 <code>p25_demod.c</code>：它是四电平的（RRC 匹配滤波、四个电平的重新校准、均衡器，'
                     'YSF 就遇到过电平校准跑飞），而且只能设一个同步字。D-STAR 要两个同步（帧头前的帧同步、每 420 ms 的数据同步）。</p>'))
    p.append(section('六、固件里的接收', '<div class="fig">%s</div><ul>'
                     '<li>通话从 P_FCS 正确的帧头开始；结束码或 300 ms 没有帧结束。</li>'
                     '<li><b>中途加入</b>：第一个数据同步 0 错、紧接的那帧 AMBE 最多纠 1 个错，马上放；否则等下一个同步确认。'
                     '只凭一个同步（错 ≤ 1），噪声里十几秒就会误认一次；合成 30 分钟噪声：协议层误入 55 次，开始通话 0 次。</li>'
                     '<li>任何一帧末尾出现数据同步就从那里重新数帧（网络上丢了帧）。</li>'
                     '<li>通话画面：MY1/MY2 大字，YOUR（CQCQCQ 显示为全部呼叫），RPT1，慢速数据的短消息放在信道名的位置。</li></ul>'
                     % SVG_PIPE))
    p.append(section('七、做法：先标准、再模型、再真信号、最后固件', '''<ol>
<li>规范：JARL 网站上的 STD 7.0（日文 PDF，网页工具解不开压缩，本地用 PyMuPDF 取文字、渲染第 84、85 页的框图和交织表）→ <code>dstar/facts.md</code>，每条注明页码和怎么验证的。</li>
<li>Python 模型 <code>dstar/py/dstar.py</code>：扰码器前 24 比特 = 70 4F 93（和大家通用的慢速数据扰码一致）。</li>
<li>给热点的测试发射器 pistar-signal-gen 加 D-STAR（MMDVM 命令 0x10/0x11/0x13）：帧头交给调制器编码，正好当标准答案。</li>
<li>电台在 M17 模式用原始录音接口录鉴频器 1.5 秒，离线解：帧头 0 错、56 帧 0 错。</li>
<li>固件解调器先写成整数的 Python 模型（<code>gmsk8k.py</code>），C 和它逐比特相同；电脑上编译固件的 D-STAR 代码跑录音和合成信号。</li>
<li>上电台：热点发，电台收，读计数和最近 64 帧，和发出的文件逐比特比。</li></ol>'''))
    res = [
        ['模型自测', '帧头编解码；18 处各错 1 比特都纠正'],
        ['热点发、离线解（−87 dBm）', '帧同步对；帧头 0 错、P_FCS 对；56 帧 0 比特错'],
        ['固件代码 vs Python 模型', '两段录音的比特逐个相同'],
        ['声码器 vs mbelib（2444 帧）', '0 纠错；每帧能量相关 0.987'],
        ['DMR 的 AMBE+2 回归', 'DVSI r33 三个文件解码、dam.pcm 编码：和改之前逐字节相同'],
        ['电台收：3 遍 × 150 帧', '450/450 放音，3 次结束码，0 次漏同步'],
        ['电台收：49 秒播报', '2444/2444 放音，无欠载；用户听过：声音、呼号、短消息可以'],
        ['中途加入（无帧头，从第 10 帧开始）', '从第一个同步后就放音（278 帧）；带帧头重发时有呼号；最后 64 帧 0 错'],
        ['合成 30 分钟噪声', '0 次误开通话'],
    ]
    for r in rows:
        if r[4]:
            last = ('，最后 64 帧误码 %d/%d' % (r[7], r[8])) if r[3] else '，没收到结束码（最后的帧里混着噪声）'
            res.append(['弱信号：电台读 %d dBm（热点功率 %d）' % (r[1], r[0]),
                        '放音 %d/%d，Golay 纠错 %.3f %%%s' % (r[4], r[5], 100 * r[6], last)])
        else:
            res.append(['弱信号：电台读 %d dBm（热点功率 %d）' % (r[1], r[0]), '收不到'])
    body = table(['测试', '结果'], res)
    if rows:
        body += weak_chart(rows) + ('<p class="cap">图 4　COM22 拔掉天线，调热点的发射功率。“Golay 纠错 / 比特”是每帧 C0、C1 共 '
                                    '47 个受保护比特里纠正的比例（误码率的估计）；绿线是最近 64 帧和发出的文件逐比特比。</p>')
    p.append(section('八、接收的测试结果', body))
    p.append(section('九、发射', '<div class="fig">%s</div>' % SVG_TX + table(['', '结果'], [
        ['编码器', '同一套分析和量化，换 D-STAR 的码表、基音、清浊音和比特位置；DMR 的编码结果逐字节不变'],
        ['zh6（58 秒中文）编码再解码的 PESQ', 'D-STAR：我们解码 2.97、mbelib 解码 2.78；DMR AMBE+2：3.05'],
        ['电脑上：固件的发射函数做 12 秒语音 → 合成 → 固件接收', '帧头、599 帧、短消息、14 次帧头重发、结束码都对'],
        ['电台对电台（433.5 MHz，50 mW）', 'COM23 → COM22 247/247、497/497；COM22 → COM23 248 发 247 收；0 纠错'],
        ['<b>MMDVMHost（热点）收我们发的</b>', '<code>received RF header from GD77 to CQCQCQ</code> … <code>BER: 0.0%</code>（改了 C1 校验位之后，3/3）'],
        ['前导长度（热点收）', '32、64、96、160、240、320 比特都收到帧头；默认 160'],
        ['编码耗时', '一帧最长约 23 ms（D-STAR 码表在 flash），长时间发射不欠载'],
    ])))
    p.append(section('九之二、语音延时：318 → 296 ms', delay_chart() +
        '<p class="cap">图 4b　一次测量的事件时间线（两台电台的延时日志，时钟经写频线对齐），和各模式对比。</p>' +
        table(['', '按 PTT → 对方出声'], [
            ['前导 160 比特', '310 – 326 ms（两个方向各 3 次）'],
            ['<b>前导 64 比特（规范值）</b>', '<b>289 – 302 ms</b>（16 次；另有一次 342、一次 1164：刚切完模式后的第一次没收到帧头）'],
        ]) + '''<ul><li><b>帧头省不掉</b>：语音帧只能排在 660 比特的帧头后面，在空中 137.5 ms，是协议决定的，所以 D-STAR 比 DMR 慢。</li>
<li><b>前导</b>：160 比特多花 20 ms，换回规范的 64。担心射频建立吃掉前导，录下自己发射的开头数过：帧同步前收到 68 个 1010，64 个都在
（芯片在射频打开后才从 FIFO 取数据）。热点用 32 – 320 比特都收到帧头。</li>
<li><b>放音起点不改</b>：本来估计能再省 25 ms，模拟后不对。接收每 32 ms 处理一块录音，帧成批到；所有相位下，现在的“攒 2 帧且第 1 帧后
40 ms”最坏余量 12 ms，改成 20 ms 只省 12 ms、余量剩 4 ms，再少就会断音。</li></ul>'''))
    p.append(section('十、热点误码 1 % → 0', '''<p>热点第一次收到我们的 D-STAR 后，MMDVMHost 报的误码率一直是 1 % 左右。用户说“不行就改热点的解码代码，
让误码率为 0”。排查下来，<b>错的是我们</b>：</p>''' + table(['怀疑', '怎么查', '结果'], [
        ['频偏', '560 / 683 / 800 / 920 四档', '0.8 – 1.2 %，不变'],
        ['发射频率', '−400 … +400 Hz', '1.0 – 1.1 %，不变'],
        ['通话头尾的坏帧', '15 秒长通话', '1.1 %，不变：错误均匀分布'],
        ['FIFO 每 30 ms 的块交接', '录下来量过零点（图 5）', '没有跳变；抖动 0.119 比特（热点自己 0.101）'],
        ['帧编码（C0 校验位等）', '真实帧解码再编回去', '2444 帧逐位相同'],
        ['<b>MMDVMHost 的逐帧误码</b>', '打开调制器调试日志', '<b>每帧只有 0 或 1 个错，从没有 2 个</b>：一个固定的比特'],
    ]) + '<div class="fig">%s</div>' % SVG_C1 + crossings_chart() +
        '<p class="cap">图 5　过零点相对理想时钟的偏差。我们的抖动稍大（升余弦成形），但这不是 1 % 的原因。</p>'
        '<p class="key">所以热点（树莓派上的 MMDVMHost）的代码不用改；改我们的编码器，把这一位填对，连发 3 次 BER 0.0 %。'
        '解码这边也把它算作错误，电台自己的误码统计和 MMDVMHost 一致。</p>'))
    p.append(section('十一、配置和 CPS', '<div class="fig">%s</div>' % SVG_CFG + table(['', '结果'], [
        ['CPS 的写频代码（测试页，12 项）', '字节写入读回、YSF 的 DG-ID 不误当经中继、块只在改过时写、读回一致'],
        ['端到端：CPS 经串口桥接读 COM22、写设置块', '只写了 1 个 4 KB 扇区（写前备份了写频数据）'],
        ['电台信道详情', 'RPT 一行显示 <code>VA3BPF B</code>，左右键切换 DIRECT'],
        ['按配置发给热点', '<code>received RF header from GD77 /DM32 to CQCQCQ</code> … <code>BER: 0.0%</code>'],
    ])))
    p.append(section('十二、坑', '''<div class="warn"><ul>
<li><b>热点什么也没收到</b>：是发射的 COM23 没接天线（50 mW，挨着的 COM22 收得到，热点收不到）。中间先后怀疑前导太短、
极性反了，都改了试，都不是；MMDVMCal 的 D-STAR 误码模式里调制器一帧都没报，才确定是射频。</li>
<li><b>热点 1 % 误码</b>：见第十节。教训：误码“每帧只有 0 或 1”这种分布本身就说明不是噪声。</li>
<li>录自己的发射时，录音开始得比按 PTT 晚（打开串口要等 0.2 秒），帧头早发完了，一度以为帧头没发对；改成先录再按 PTT。</li>
<li><b>DVSI 测试包里没有 D-STAR</b>：先花时间逐个速率试，才转去找真实帧（热点上 ircDDBGateway 的播报文件）。</li>
<li><b>DSD 的帧头代码是 GPL</b>（来自 ON1ARF），我们的许可证有非商用条款，和 GPL 不兼容：没用，帧头全按规范写。</li>
<li><b>热点丢帧</b>：测试发射器按缓冲区空间一口气送满，帧头（调制器加前导）占的比一帧多，两帧被拒（NAK 5）。录音里两帧不见了，
一度像是解调错——按帧号对回文件才看清。改成留 12 个单位。</li>
<li><b>前导 1010 自相关</b>：离线解调第一次用“前导 + 帧同步”做相关，1010 错一位也像，锁错了位置；改用数据同步当锚点。</li>
<li><b>解调器刚锁定只给出 24 个比特</b>，协议层却要 25 比特前导 + 15 比特帧同步：电台上帧头一个都没认出。搜索时改用 24 比特，CRC 不对就丢掉。</li>
<li>声码器重构时漏了一个变量声明，编译失败但旧的可执行文件还在，回归“通过”了一次——之后先删旧文件再编。</li>
<li>有一次中途加入的测试放了 317 帧（预期 258），之后 5 次都正好；分段录音里帧号连续、没有重复。原因没找到，留着观察。</li>
<li>刷机重启后 VFO 的模式回到 M17：只在内存里的 VFO 改动在刷机重启时丢掉，每次刷完要重新切。</li></ul></div>'''))
    p.append(section('十三、还没做', '''<ul><li>两台电台之间的音质由用户试听；和 ICOM 电台空中互通（手头没有）。</li>
<li>多个中继（现在全局一个）；最近通话里记录 D-STAR；GPS / D-PRS、快速数据；单音帧（现在当静音）。</li>
<li>纯软件发射（自己做高斯成形）：热点已经 0 误码，不急；以后 M17（α = 0.5）也用得上。</li>
<li>编码一帧最长 23 ms：D-STAR 码表放进 RAM 可以再快。两台电台现在刷的是带延时日志的测试版（DELAY_LOG=1）。</li>
<li>推送分支、开 PR：等用户确认。</li></ul>'''))
    html = ('<!doctype html>\n<html lang="zh">\n<head>\n<meta charset="utf-8">\n<meta name="viewport" content="width=device-width, '
            'initial-scale=1">\n<title>D-STAR</title>\n<link rel="stylesheet" href="https://fonts.googleapis.com/css2?'
            'family=Noto+Sans+SC:wght@400;500;700&family=JetBrains+Mono:wght@400;600&display=swap">\n%s\n</head>\n<body>\n<main>\n'
            '%s</main>\n</body>\n</html>\n' % (style, ''.join(p)))
    open(out, 'w', encoding='utf-8', newline='\n').write(html)
    print('wrote %s (%d KB)' % (out, len(html) // 1024))


if __name__ == '__main__':
    main()
