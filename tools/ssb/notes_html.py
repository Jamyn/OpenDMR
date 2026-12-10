"""The illustrated SSB transmit write-up for the ai repo (OpenDM32/notes/ssb_tx.html): diagrams as inline SVG, charts
from the measurements of 2026-12-05 (tools/ssb/data/ssb_measurements.npz, see extract_measurements.py), one
self-contained file.

  python tools/ssb/notes_html.py OUT.html STYLE.css

STYLE.css: the <style> block of the other notes (sms.html), so they look alike.
"""
import base64
import io
import os
import sys

import numpy as np
import matplotlib

matplotlib.use('Agg')
import matplotlib.pyplot as plt  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
M = np.load(os.path.join(HERE, 'data', 'ssb_measurements.npz'))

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

def pa_chart():
    c = M['pa_curve']
    dac, amp, ph = c[:, 0], c[:, 1] / c[-1, 1], c[:, 2]
    fig, (a1, a2) = plt.subplots(1, 2, figsize=(11, 3.2))
    a1.plot(dac, amp, 'o-', color=BLUE)
    a1.axvline(1204, color=GREY, ls='--', lw=0.8); a1.text(1215, 0.85, '功率 1 档的驱动 1204', color=GREY, fontsize=9)
    a1.set_xlabel('PA 偏置 DAC B'); a1.set_ylabel('载波幅度（相对 2400 时）'); a1.set_title('AM-AM：拐点约 1100，2400 接近饱和', fontsize=10)
    a1.grid(alpha=0.3)
    a2.plot(dac, ph, 'o-', color=RED)
    a2.axhline(0, color=GREY, lw=0.8)
    a2.set_xlabel('PA 偏置 DAC B'); a2.set_ylabel('射频相位（度，相对 1600）'); a2.set_title('AM-PM：拐点以下几十度，顶端 −19°', fontsize=10)
    a2.grid(alpha=0.3)
    return png(fig)


def pa_step_chart():
    t = np.arange(400) * 0.05   # ms: 50 us a point, one period of the 50 Hz square
    fig, ax = plt.subplots(figsize=(11, 3.0))
    ax.plot(t, M['pa_step_1400'], color=BLUE, label='小信号 1400 / 1600')
    ax.plot(t, M['pa_step_1000'], color=ORANGE, label='大信号 1000 / 1600（穿过拐点）')
    ax.set_xlabel('时间（ms，一个 50 Hz 方波周期）'); ax.set_ylabel('载波幅度（归一化）')
    ax.set_title('PA 偏置线的阶跃：小信号是 τ ≈ 1 ms 的指数；大信号开头的“快跳”是拐点造成的假象', fontsize=10)
    ax.legend(fontsize=9); ax.grid(alpha=0.3)
    return png(fig)


def fm_freq_chart():
    lf = M['fm_lf']; hf = M['fm_hf']
    f = np.logspace(0, np.log10(3500), 300)
    shelf = np.abs(0.52 + 0.187 / (1 + 1j * f / 32.0))
    fig, ax = plt.subplots(figsize=(11, 3.2))
    ax.semilogx(lf[:, 0], lf[:, 2], 'o', color=BLUE, label='流式正弦（ssb fm，1–2000 Hz）')
    ax.semilogx(hf[:, 0], hf[:, 1], 's', color=ORANGE, label='静态单正弦（TX RAM 循环，125–3500 Hz）')
    ax.semilogx(f, shelf, color=GREEN, label='模型 0.52 + 0.187 / (1 + j f / 32 Hz)')
    ax.set_xlabel('调制频率（Hz）'); ax.set_ylabel('频偏（Hz / 单位）'); ax.set_ylim(0, 0.8)
    ax.set_title('HR_C7000 FM 通路（TX RAM → 射频）：直流 0.707，200 Hz 以上 0.52，2.3 kHz 以上滚降', fontsize=10)
    ax.legend(fontsize=9); ax.grid(alpha=0.3, which='both')
    return png(fig)


def fm_amp_chart():
    a = M['fm_amp']
    fig, (a1, a2) = plt.subplots(1, 2, figsize=(11, 3.0))
    a1.semilogx(a[:, 1], a[:, 2], 'o-', color=BLUE)
    a1.set_xlabel('750 Hz 正弦的幅度（TX RAM 单位）'); a1.set_ylabel('增益（Hz / 单位）'); a1.grid(alpha=0.3, which='both')
    a1.set_title('交流（VCO）支路：增益随幅度上升（直流支路始终 0.705）', fontsize=10)
    a2.semilogx(a[:, 1], a[:, 4], 'o-', color=RED, label='二次谐波')
    a2.semilogx(a[:, 1], a[:, 5], 's-', color=ORANGE, label='三次谐波')
    a2.set_xlabel('幅度（单位）'); a2.set_ylabel('dB（相对基波）'); a2.legend(fontsize=9); a2.grid(alpha=0.3, which='both')
    a2.set_title('谐波：二次 −17…−26 dB，偶次失真', fontsize=10)
    return png(fig)


def stairs_chart():
    s = M['stairs']; t = np.arange(s.shape[1]) * 0.1
    fig, ax = plt.subplots(figsize=(11, 3.2))
    ax.plot(t, s[0] * 0.707, color=GREY, lw=1, label='输入 × 0.707（直流增益）')
    ax.plot(t, s[1], color=BLUE, lw=1.4, label='实测瞬时频率')
    ax.set_xlabel('时间（ms，一个 64 ms 周期：每 2 ms 升 400 单位，再降回来）'); ax.set_ylabel('频偏（Hz）')
    ax.set_title('台阶：每级瞬时跳变大小与电平无关（无静态弯曲），但上升 ≈150 Hz、下降 ≈200 Hz，且有迟滞', fontsize=10)
    ax.legend(fontsize=9); ax.grid(alpha=0.3)
    return png(fig)


def spectra_chart():
    fig, axes = plt.subplots(2, 2, figsize=(11, 5.6))
    items = [('spec_tone_usb', 'USB 单音 1 kHz：+1003 Hz，对边带和载波 < −65 dB', 3000),
             ('spec_tt_close', '双音 1000 + 1200 Hz（模型补偿 + 门控）', 3000),
             ('spec_tt_wide', '双音 700 + 1900 Hz（同上）：包络跟不上 1.2 kHz 拍频', 4000),
             ('spec_voice', '真实话音（麦克风，门控 1000）：对边带约 −19 dB', 4500)]
    for ax, (k, title, span) in zip(axes.ravel(), items):
        f, p = M[k]
        m = np.abs(f) <= span
        ax.plot(f[m], p[m], color=BLUE, lw=0.8)
        ax.axvline(0, color=GREY, lw=0.8, ls='--')
        ax.set_ylim(-80, 3); ax.set_title(title, fontsize=9.5); ax.grid(alpha=0.3)
        ax.set_xlabel('相对载波（Hz）'); ax.set_ylabel('dB')
    fig.tight_layout()
    return png(fig)


def progress_chart():
    stages = ['最初', '对齐\n−17', '模型补偿\n+延时 −25', '+零点 DAC 0\n+门控 1000']
    close = [-18, -19, -36, -40]
    wide = [-10, -10, -12, -14.5]
    x = np.arange(len(stages))
    fig, ax = plt.subplots(figsize=(11, 3.0))
    ax.bar(x - 0.18, close, 0.36, color=BLUE, label='1000 + 1200 Hz（200 Hz 拍频）')
    ax.bar(x + 0.18, wide, 0.36, color=ORANGE, label='700 + 1900 Hz（1200 Hz 拍频）')
    ax.set_xticks(x); ax.set_xticklabels(stages, fontsize=9); ax.set_ylabel('三阶互调（较差一侧, dB）')
    ax.set_title('双音互调的改进过程（峰值 50%）', fontsize=10); ax.legend(fontsize=9); ax.grid(alpha=0.3, axis='y')
    ax.invert_yaxis()
    return png(fig)


# ---- diagrams (SVG) ----

SVG_POLAR = '''<svg viewBox="0 0 900 250" role="img" aria-label="极坐标 SSB">
<defs><marker id="ar" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="7" markerHeight="7" orient="auto"><path d="M0,0 L10,5 L0,10 z" class="arr"/></marker></defs>
<rect x="10" y="95" width="120" height="56" rx="6" class="box"/><text x="70" y="118" text-anchor="middle" class="t">话音 / 测试音</text><text x="70" y="137" text-anchor="middle" class="tm">8 kHz 实信号</text>
<rect x="165" y="95" width="150" height="56" rx="6" class="box"/><text x="240" y="118" text-anchor="middle" class="t">解析信号 z(t)</text><text x="240" y="137" text-anchor="middle" class="tm">复数 FIR 300–2700 Hz</text>
<path d="M130 123 L163 123" class="ln" marker-end="url(#ar)"/>
<rect x="350" y="30" width="150" height="56" rx="6" class="box"/><text x="425" y="53" text-anchor="middle" class="t">相位 arg z</text><text x="425" y="72" text-anchor="middle" class="tm">CORDIC → 瞬时频率</text>
<rect x="350" y="160" width="150" height="56" rx="6" class="box"/><text x="425" y="183" text-anchor="middle" class="t">包络 |z|</text><text x="425" y="202" text-anchor="middle" class="tm">CORDIC → PA 驱动</text>
<path d="M315 115 L348 62" class="ln" marker-end="url(#ar)"/><path d="M315 131 L348 186" class="ln" marker-end="url(#ar)"/>
<rect x="535" y="30" width="170" height="56" rx="6" class="blkbox"/><text x="620" y="53" text-anchor="middle" class="tw">FM 调制（频率通路）</text><text x="620" y="72" text-anchor="middle" class="tw2">TX RAM → HR_C7000 → VCO</text>
<rect x="535" y="160" width="170" height="56" rx="6" class="hdrbox"/><text x="620" y="183" text-anchor="middle" class="tw">幅度调制（包络通路）</text><text x="620" y="202" text-anchor="middle" class="tw2">PA 偏置 DAC B</text>
<path d="M500 58 L533 58" class="lns" marker-end="url(#ar)"/><path d="M500 188 L533 188" class="lnh" marker-end="url(#ar)"/>
<rect x="745" y="95" width="140" height="56" rx="6" class="box"/><text x="815" y="118" text-anchor="middle" class="t">PA 输出</text><text x="815" y="137" text-anchor="middle" class="tm">A(t)·cos(ωt + φ(t))</text>
<path d="M705 58 L780 58 L800 93" class="lns" marker-end="url(#ar)"/><path d="M705 188 L780 188 L800 153" class="lnh" marker-end="url(#ar)"/>
<text x="350" y="20" class="tm">要求：两路时间对齐（实测 FM 通路慢 2.2 ms）；包络带宽要到 2–3 kHz；频率通路要线性、直流准确</text>
</svg>'''

SVG_PATH = '''<svg viewBox="0 0 900 270" role="img" aria-label="硬件通路">
<defs><marker id="ar2" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="7" markerHeight="7" orient="auto"><path d="M0,0 L10,5 L0,10 z" class="arr"/></marker></defs>
<rect x="10" y="20" width="160" height="230" rx="8" class="box"/><text x="90" y="42" text-anchor="middle" class="t">MCU（中断 8020 Hz）</text>
<text x="22" y="70" class="tm">· 麦克风块 80 采样</text><text x="22" y="90" class="tm">· FIR + ALC</text><text x="22" y="110" class="tm">· CORDIC 相位 / 幅度</text><text x="22" y="130" class="tm">· 频率 → 搁架均衡</text><text x="22" y="150" class="tm">· 偏置线模型 + 门控</text>
<text x="22" y="185" class="tv">ssb_tx.c tick()</text>
<rect x="215" y="20" width="200" height="110" rx="8" class="box"/><text x="315" y="42" text-anchor="middle" class="t">HR_C7000 基带</text>
<text x="227" y="64" class="tm">FM 模式，音频源 = TX RAM</text><text x="227" y="82" class="tm">512 采样乒乓，大端 16 位</text><text x="227" y="100" class="tm">FM_ADDR_SW：CPU 可写哪一半</text><text x="227" y="118" class="tm">两点调制，byte 0 定频偏</text>
<rect x="460" y="20" width="190" height="110" rx="8" class="box"/><text x="555" y="42" text-anchor="middle" class="t">FD6818（BK4819 同源）</text>
<text x="472" y="64" class="tm">0x50 = 0x3B18（DMR 值）</text><text x="472" y="82" class="tm">MIC_MUT 拉低：调制来自基带</text><text x="472" y="100" class="tm">锁相环 + VCO（≈32 Hz 交接）</text><text x="472" y="118" class="tm">关亚音</text>
<rect x="215" y="160" width="200" height="90" rx="8" class="box"/><text x="315" y="182" text-anchor="middle" class="t">DAC B → PA 偏置</text><text x="227" y="204" class="tm">RC ≈ 1 ms（≈160 Hz）</text><text x="227" y="222" class="tm">拐点 1100，饱和 2400</text><text x="227" y="240" class="tm">PA 开关脚：关断约 50 µs</text>
<rect x="695" y="80" width="190" height="90" rx="8" class="box"/><text x="790" y="102" text-anchor="middle" class="t">PA → 天线</text><text x="707" y="124" class="tm">AM-PM：拐点下几十度</text><text x="707" y="142" class="tm">433.5 MHz 测试</text><text x="707" y="160" class="tm">HackRF 2 MS/s 录</text>
<path d="M170 75 L213 75" class="lns" marker-end="url(#ar2)"/><path d="M415 75 L458 75" class="lns" marker-end="url(#ar2)"/>
<path d="M650 75 L693 110" class="lns" marker-end="url(#ar2)"/>
<path d="M170 205 L213 205" class="lnh" marker-end="url(#ar2)"/><path d="M415 205 L693 150" class="lnh" marker-end="url(#ar2)"/>
<text x="425" y="150" class="tm">包络（幅度）</text><text x="425" y="15" class="tm">瞬时频率（相位）</text>
</svg>'''

SVG_TIMING = '''<svg viewBox="0 0 900 220" role="img" aria-label="乒乓缓冲与对齐">
<text x="20" y="22" class="tm">TX RAM：两半各 256 采样（32 ms）。FM_ADDR_SW 翻转 = 基带开始放另一半；中断把这一刻当作两路的共同时钟。</text>
<rect x="20" y="40" width="400" height="40" class="hdr"/><text x="220" y="65" text-anchor="middle" class="tw">半区 A：基带正在播放（play_pos++）</text>
<rect x="420" y="40" width="400" height="40" class="blk"/><text x="620" y="65" text-anchor="middle" class="tw">半区 B：中断每拍写一个新采样（write_pos++）</text>
<text x="20" y="104" class="t">每个中断节拍（8020 Hz，比 8 kHz 略快，写满就等）：</text>
<text x="40" y="128" class="tm">① 读 FM_ADDR_SW，翻转了就重设两个指针；② PA 驱动 = env[播放位置 + 延时]（延时 −25 采样 ≈ 3.1 ms）经偏置线模型；</text>
<text x="40" y="148" class="tm">③ 算下一个采样：信号源 → 解析信号 → 相位/幅度 → 频率值写 TX RAM（大端），包络值写 env[] 同一位置（bit 15 = 门控）。</text>
<path d="M120 170 L120 200" class="dash"/><text x="128" y="195" class="tm">PA 看到包络的时刻</text>
<path d="M330 170 L330 200" class="dash"/><text x="338" y="195" class="tm">FM 通路输出同一采样的频率（晚 ≈ 2.2 ms + 偏置线 1 ms 已用模型补偿）</text>
</svg>'''


def section(title, body):
    return '<section><h2>%s</h2>%s</section>\n' % (title, body)


def table(head, rows):
    h = ''.join('<th>%s</th>' % c for c in head)
    r = ''.join('<tr>%s</tr>' % ''.join('<td>%s</td>' % c for c in row) for row in rows)
    return '<div class="tbl"><table><tr>%s</tr>%s</table></div>' % (h, r)


def fig(svg_or_img, caption):
    return '<div class="fig">%s</div><p class="cap">%s</p>' % (svg_or_img, caption)


EXTRA_STYLE = '''<style>
svg .blkbox { fill: var(--sig); } svg .hdrbox { fill: var(--sig2); }
svg .lnh { stroke: var(--sig2); stroke-width: 1.6; fill: none; }
svg .tw2 { fill: #fff; font: 11px var(--font-body); }
</style>'''


def main():
    out, style_path = sys.argv[1], sys.argv[2]
    style = open(style_path, encoding='utf-8').read()
    p = []
    p.append('<header><h1>DM32 上的 SSB 发射：从可行性到话音（实现过程全记录）</h1><p class="lede">2026-12-05 · OpenDMR 分支 '
             '<code>feature/ssb-tx</code>（4e1a364 → 07564f4，五个提交，未推送）· COM22 发射、HackRF One 测量、IC-705 / '
             'COM23 收听 · 本文所有数字都来自当天在空中的实测</p></header>')

    p.append(section('概要', '''<div class="key"><ul>
<li><b>做成了</b>：USB / LSB 信道按 PTT 就发麦克风 SSB。IC-705 往下调 100 Hz 后听感“还不错”。</li>
<li><b>方法</b>：FD6818 只会 FM，所以用<b>极坐标（EER）</b>：瞬时频率走 HR_C7000 的 FM 通路（软件逐点写 TX RAM），包络走 PA 偏置 DAC。</li>
<li><b>指标</b>：单音对边带和载波 &lt; −65 dB；双音 1000+1200 Hz 三阶互调约 −36…−40 dB，700+1900 Hz 约 −15 dB；真实话音对边带约 −19 dB，带外约 −25 dB。</li>
<li><b>瓶颈</b>（按影响排序）：① VCO 交流支路的非线性（动态、不对称，增益 0.38→0.61，二次谐波 −17…−26 dB）；② PA 偏置线 1 ms 的 RC（模型补偿后已不是主因）；③ FM 通路 2.3 kHz 以上的滚降（限制对边带）。</li>
<li><b>排除了</b>：FD6818 频率寄存器（换频断载 0.55 ms）、DAC A/C、FD6818 发射滤波 / 限幅 / 压扩 / 麦克风 AGC、PA 的 AM-PM（模型里只占 0.4 dB）、方向相关增益补偿。</li>
</ul></div>'''))

    p.append(section('一、原理：只会 FM 的芯片怎么发 SSB', fig(SVG_POLAR, '图 1　极坐标（包络消除与恢复，EER）：任何窄带信号都可写成 A(t)·cos(ωt + φ(t))。'
             '把 SSB 的解析信号拆成相位和幅度，相位用 FM 调制器发（瞬时频率 = dφ/dt），幅度用 PA 的偏置去调。') +
             '''<p>难点在于两路都得“像线性器件一样”工作：频率通路要把瞬时频率（直流到 3 kHz 以上，包络零点处有尖峰）原样变成射频频偏，
包络通路要把 0 到峰值的幅度按 2–3 kHz 的带宽送到 PA，而且两路要对齐到几十微秒。下面每一节都是在逼近这三点。</p>'''))

    p.append(section('二、找通路：试过的路和结果', table(['通路', '怎么试', '结果'], [
        ['FD6818 频率寄存器 0x38/0x39', '发射中用 <code>call fd68xx_set_frequency</code> 改', '❌ 单写不生效'],
        ['同上 + 清 / 置 VCO 校准位（卫星跟踪的做法）', '<code>trx_dmr_burst_tx()</code> 在芯片上连续写', '❌ 每次换频断载 0.35 ms + 扰动 0.2 ms，与步进大小无关'],
        ['DAC A / DAC C', 'FM 发射中改', '❌ 对频率无影响'],
        ['SIG_CENTER（MOD1 / MOD2 偏置）', 'DMR 发射中改', 'MOD2 每档约 35 Hz，直流耦合；MOD1 无效（FM 发射时都无效）'],
        ['<b>HR_C7000 FM 模式，音频源 = TX RAM</b>', '手册“audio source is TX RAM”；FD6818 0x50 = DMR 值、MIC_MUT 低', '✅ 直流耦合、线性（直流），0.70 Hz/单位；<b>采样是大端</b>'],
        ['<b>PA 偏置 DAC B</b>', '发射中扫值', '✅ 约 40 dB 可用范围；但带宽只有约 160 Hz（见第四节）'],
        ['FD6818 0x36 PA 增益', '发射中扫 gain1 / gain2', '❌ 外部 PA 已饱和，只起开关作用'],
    ]) + fig(SVG_PATH, '图 2　最终用的硬件通路。蓝线：瞬时频率；橙线：包络。')))

    p.append(section('三、固件实现', fig(SVG_TIMING, '图 3　8 kHz 中断与乒乓缓冲。两路共用 FM_ADDR_SW 的翻转作为时钟，不会漂；'
             '包络比频率提前，靠 env[] 环形缓冲加可调延时对齐。') + table(['文件', '内容'], [
        ['<code>src/services/ssb_tx.c/.h</code>', '中断 tick()（TIMER4，第 3 组，向量 36）、CORDIC（旋转和矢量模式，16 次迭代，2^32 一圈）、'
         '“已发相位”跟踪（频率限幅 ±3.5 kHz，限掉的相位之后补回）、偏置线模型、门控、麦克风 FIR + ALC、合成元音、FM 搁架均衡'],
        ['<code>src/drivers/modem.c</code>', '<code>modem_fm_ram_transmit()</code> 保存 / 设置 / 恢复：FM_BANDWIDTH 0（关带通和预加重）、'
         'FM_DEV_COEF 0x0F0A25（限幅放到顶）、AUDIO_CONTROL 0x03 保留 bit 4（麦克风采集）、WORK_MODE 0x80、FM_PTT 1；'
         '<code>modem_fm_ram_put()</code> 大端写；<code>modem_mic_gain()</code>'],
        ['<code>src/drivers/trx_fd68xx.c</code>', '<code>trx_tx_baseband()</code>：0x50 切到 0x3B18 并恢复（FD6818 / FD6818B 共用）'],
        ['<code>src/services/radio_tx.c</code>', '<code>radio_ssb_test()</code>（串口测试）、TX_SSB 后端（USB / LSB 信道 PTT：先开麦克风采集再启中断）'],
        ['<code>src/app/cli_radio.c</code>', '串口命令 <code>ssb tone / env / wave / fm / off</code>（docs/cli.md）'],
    ]) + table(['可调变量（dm32dbg / mem set）', '默认', '含义'], [
        ['ssb_tx_env_delay', '−25', '包络取播放位置之后第几个采样（FM 通路慢 2.2 ms，偏置线 1 ms 由模型补）'],
        ['ssb_tx_line_step / _gain', '481 / 2179', '偏置线模型：每采样步长 1−e^(−T/1ms)（Q12）及其倒数（Q8）'],
        ['ssb_tx_gate', '1000', '包络低于此值（Q15，相对曲线顶端）时关 PA 开关'],
        ['ssb_tx_freq_eq, _eq_gain / _fb / _alpha', '1, 5520 / 8452 / 813', 'FM 通路搁架的逆（转折 32 Hz，直流保持 1）'],
        ['ssb_tx_unit_scale', '11334', '频率步进 → TX RAM 单位（0.7058 Hz/单位）'],
        ['ssb_tx_mic_peak / _agc_max', '16384 / 16384', '话音峰值 50%，ALC 最大 64 倍'],
    ])))

    p.append(section('四、包络通路：PA 偏置', fig(pa_chart(), '图 4　PA 的静态曲线（50 Hz 方波，测试电平与 1600 交替，取稳定段）。AM-AM 与固件里的表吻合。') +
             fig(pa_step_chart(), '图 5　关键发现：偏置线是 τ ≈ 1 ms 的单极点低通（≈160 Hz）。早先用串口手动改 DAC 测到的“上升 360 µs”，'
             '是大阶跃时偏置电压正好穿过 PA 拐点、幅度看起来跳得快的假象。') + '''<ul>
<li><b>预加重不行</b>：k = τ/T ≈ 8 时 DAC 余量不够，无状态预加重在被限幅时不会“一直推到位”。</li>
<li><b>模型补偿</b>：中断里模拟偏置线电压，每采样输出“一步把电压推到目标”的驱动值，限幅到 0–4095 后用实际值更新模型（被限幅时就是 bang-bang）。</li>
<li><b>零点改为 DAC 0</b>（原来 900）：偏置放电慢，零点“压不下去”（停在 0.38）；改成 0 后包络更深，停顿时也不再漏载波。</li>
<li><b>门控</b>：包络很小时直接关 PA 开关（约 50 µs），人为造出深零点；1000 时两组双音都最好。</li>
<li><b>对齐</b>：双音时包络零点应与相位翻转同时。实测相位翻转晚 2.16 ms（25 次，σ 0.06 ms）→ 延时 −17；加模型补偿后 −25。</li>
</ul>''' + fig(progress_chart(), '图 6　双音三阶互调随各项改进的变化。1200 Hz 拍频受偏置线下降沿（DAC 只能到 0）限制。')))

    p.append(section('五、麦克风通路', '''<ul>
<li><b>采集</b>：沿用 P25 / M17 的 <code>sound_mic_start()</code> / <code>sound_mic_take()</code>（HR_C7000 codec ADC，PCM 写中断每 10 ms 80 采样）。
在 FM-TX-RAM 模式下照样工作；<code>sound_mic_take()</code> 放进 RAM，中断里取块，攒三块、丢第一块再开始，防抖动。</li>
<li><b>解析信号</b>：63 阶复数 FIR（Kaiser 6 的 1250 Hz 低通搬到 1500 Hz、×2），300–2700 Hz 只留正频率，带通和希尔伯特一步完成，对边带 −69 dB（量化后）。</li>
<li><b>ALC</b>：峰值处每采样降 1/32；回升约 4.5 dB/s（Q16 精度，否则低位全靠 +1 线性涨）；两次 PTT 之间保留，首次 16 倍，最大 64 倍。</li>
<li><b>电平</b>：第一次空中测试“听不清”，原因是 FIR 输入右移 3 位，话音只剩五六位精度，PA 一直在拐点附近；改右移 1 位。</li>
<li><b>削波</b>：SSB 原来用 FM 的麦克风增益 26（GCR_ADCL 越大增益越大），码值打满；改用 DMR 的 16（低 10 dB）。之后大声说话 −21199…+27743，触顶 0 次。</li>
<li><b>启动冲击</b>：缓冲区与接收播放共用，里面残留旧音频 → 先 <code>sound_mic_start()</code> 清空再启中断；但它设的 AUDIO_CONTROL bit 4 会被基带设置抹掉，要保留；去直流滤波器以第一个采样为初值；增益切换的直流跳变让调试计数跳过开头 0.2 s。</li>
<li><b>注意</b>：插着写频线时机器自身麦克风是断开的 —— 话音测试必须拔线，调试计数存在 RAM 里，插回线再读。</li>
</ul>'''))

    p.append(section('六、空中测试', fig(spectra_chart(), '图 7　HackRF 录到的频谱（载波在 0）。') + table(['测试', '结果'], [
        ['USB / LSB 单音 1 kHz', '+1003 / −1009 Hz；对边带、载波 &lt; −65 dB；杂散约 −55 dB（±64 Hz）'],
        ['双音 1000 + 1200 Hz', '三阶 −36…−49 dB / −28…−31 dB，五阶 −34…−41 dB，对边带 −35…−42 dB'],
        ['双音 700 + 1900 Hz', '三阶 −12…−15 dB / −19…−22 dB（包络带宽不够）'],
        ['真实话音（IC-705）', '先听不清 → 修电平、削波、启动冲击；IC-705 需调 −100 Hz（0.23 ppm，两台晶振差）后“还不错”'],
        ['真实话音（HackRF）', '对边带中位数 −14.7 → −18.8 dB（加门控），带外 3–6 kHz −25.5 dB'],
        ['流式送数', '整个过程 late = 0、麦克风欠载 0；中断（FIR + 3 次 CORDIC）跟得上'],
    ])))

    p.append(section('七、客观评估：合成元音 + 链路模型', '''<p>耳朵不可靠，于是做了一个闭环指标：固件里放两个基频不成整数比的“元音”（125 Hz 和 173.9 Hz，谐波同相，峰均比 18 dB），
走和麦克风完全一样的处理链发出去；HackRF 录下后做真正的 USB 解调，<b>落在两组谐波上的能量是信号，其余是失真</b>（SDR）。
同时写了一个 Python 链路模型（实测的 FM 通路、PA 曲线、偏置线），模型与空中实测对得上，就能离线评估补偿方法。</p>''' + table(['步骤', '模型', '空中'], [
        ['什么都不补（实测 FM 通路）', 'SDR 0.4 dB', 'SDR −1.7 dB'],
        ['+ 搁架均衡（转折 32 Hz）', '22.7 dB', '<b>2.5 dB</b>'],
        ['+ PA 的 AM-PM（加进模型）', '22.3 dB', '—'],
        ['方向相关增益补偿', '—', '更差（−5…−11 dB），已撤回'],
    ]) + fig(fm_freq_chart(), '图 8　FM 通路频响。之前一次多正弦测量偏高约 10%，低频还出现假凸起，以流式正弦为准。搁架就是锁相环把调制交给 VCO 的过渡；'
             '第一版均衡器按静态阶跃拟合（τ 2.06 ms、带相位滞后）是错的，越补越差。') +
             fig(fm_amp_chart(), '图 9　剩下 20 dB 的来源：VCO 交流支路非线性。直流（锁相环内）线性；改 RF_MOD_BIAS_CTRL byte 0 时直流交流同比缩放，'
             '频偏小时更线性；FD6818 的发射滤波、频偏限制、压扩器（0x31=0）、麦克风 AGC（0x19 bit15=1）都不影响。') +
             fig(stairs_chart(), '图 10　台阶测试否定了“静态曲线”：每级跳变大小与电平无关，所以查表预失真无从下手；上下不对称和迟滞说明是动态的。'
             '按上下系数补偿（带 32 Hz 回拉）对 750 Hz 二次谐波毫无作用。')))

    p.append(section('八、坑（测量、分析、工具）', '''<div class="warn"><ul>
<li><b>E 盘卡死</b>：HackRF 和 USB 硬盘在同一个 Hub 上，硬盘间歇掉线，读 E 盘的程序（含钩子）全挂 → HackRF 换口。</li>
<li><b>make 不重编</b>：E 盘 2 秒时间戳，改常量后 make 认为没变（刷了 0 扇区）→ 改完一律 <code>make clean</code>。</li>
<li><b>载波参考</b>：用带 88.5 Hz 亚音的 FM 段找峰值会偏 300 Hz；用 FM 段瞬时频率的平均值，或测试期间关亚音。</li>
<li><b>“发射开始”门限</b>：用“最大值的 20%”时，双音峰值远高于 FM 载波，会把第一段测试当成开始 → 用固定门限 0.02。</li>
<li><b>折叠周期</b>：方波按播放出去的 8 kHz 生成，不是定时器的 8020 Hz。</li>
<li><b>单音落在 1003 Hz</b>：频偏系数应为 0.7058（11334），不是 0.7034。</li>
<li><b>拟合混叠</b>：8 kHz 采样时 2000 Hz 的二、三次谐波落在奈奎斯特附近或混叠回基波，拟合矩阵退化。</li>
<li><b>分析解调</b>：取复基带实部是双边带检波，会把对边带折进音频，比真接收机听起来更脏；要先滤掉负频率。</li>
<li><b>静态 vs 流式</b>：多正弦静态循环测出的频响和单正弦、流式结果不一致（偏高 10%），以后者为准。</li>
<li><b>串口命令时序</b>：<code>ptt on</code> 只是交给电台任务，紧接着切 SSB 会被拒绝，要等约 0.5 s；USB 信道按 PTT 已自动起 SSB，测单音前要先 <code>ssb off</code>。</li>
<li><b>PowerShell</b> 会吃掉传给 python 的 JSON 引号 → 用 bash；<b>MSYS awk</b> 会把 <code>/…/</code> 当路径改写 → 用 grep。</li>
<li><b>写错地址</b>：恢复列表里差点把均衡器系数写进 <code>ssb_tx_agc_max</code>；每次换编译都从 nm 重新取地址。</li>
<li><b>频偏</b>：两台机器差 100 Hz（0.23 ppm）SSB 就听不懂，FM 毫无感觉。</li>
</ul></div>'''))

    p.append(section('九、现状与下一步', '''<ul>
<li>代码：<code>feature/ssb-tx</code> 五个提交（4e1a364 极坐标测试、7e5fe74 偏置线模型、25d9c0c 麦克风 SSB、8f0599e 合成元音与削波计数、07564f4 搁架均衡与流式 FM 测试），未推送、未开 PR。</li>
<li>工具：<code>tools/ssb/extract_measurements.py</code>（从录音取图表数据）、<code>tools/ssb/notes_html.py</code>（本文）；测试和分析脚本（fw_plan、sdr、simchain、imd、fmlf、stairs_an 等）复制在 <code>tools/ssb/lab/</code>，里面写死了当天各次编译的变量地址和路径，只作参考，复用前要按 nm 改地址。</li>
<li>还没做（若做成正式功能）：发射切换移进电台任务（现在串口任务直接调用）；功率档位 → SSB 峰值；界面 USB/LSB 不再显示“只收”；
PA 曲线和 FM 通路在 VHF 及其他频点重测（现在只测了 433.5 MHz 一台机器）；LSB 实测。</li>
<li>继续压失真：唯一剩下的方向是锁相环 + 方向不对称 VCO 的动态模型再求逆，研究性质，结果不确定。</li>
</ul>'''))

    html = ('<!doctype html>\n<html lang="zh">\n<head>\n<meta charset="utf-8">\n<meta name="viewport" content="width=device-width, '
            'initial-scale=1">\n<title>DM32 SSB 发射</title>\n<link rel="stylesheet" href="https://fonts.googleapis.com/css2?'
            'family=Noto+Sans+SC:wght@400;500;700&family=JetBrains+Mono:wght@400;600&display=swap">\n%s\n%s\n</head>\n<body>\n<main>\n'
            '%s</main>\n</body>\n</html>\n' % (style, EXTRA_STYLE, ''.join(p)))
    open(out, 'w', encoding='utf-8', newline='\n').write(html)
    print('wrote %s (%d KB)' % (out, len(html) // 1024))


if __name__ == '__main__':
    main()
