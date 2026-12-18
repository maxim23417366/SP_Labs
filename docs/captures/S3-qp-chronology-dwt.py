"""Хронологія AO у S3-qp за мітками DWT (EVT t_us=...). Без аналізатора."""
import re, sys
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

RAW = sys.argv[1]
OUT = sys.argv[2]

ev = []
for l in open(RAW, errors="ignore"):
    m = re.match(r"EVT t_us=(\d+) name=(\w+)", l)
    if m:
        ev.append((int(m.group(1)), m.group(2)))
ev.sort()

# lanes: (label, y)
LANES = ["ISR (EXTI)", "Buttons (9)", "Security (7)", "Lock (6)", "Flash (5)", "Console (3)", "Camera (1)"]
Y = {n: len(LANES) - 1 - i for i, n in enumerate(LANES)}

C_ISR, C_AO, C_CAM, C_FL, C_CON, C_LOCK = "#d1495b", "#2e86ab", "#8a8a8a", "#e0a100", "#5c946e", "#6a4c93"


def window(t0, a_ms, b_ms):
    a, b = t0 + a_ms * 1000, t0 + b_ms * 1000
    return [((t - t0) / 1000.0, n) for t, n in ev if a <= t <= b]


def pairs(w, start, end):
    out, st = [], None
    for t, n in w:
        if n == start:
            st = t
        elif n == end and st is not None:
            out.append((st, t)); st = None
    return out


def lane_axes(ax, title, xl):
    ax.set_yticks(range(len(LANES)))
    ax.set_yticklabels(list(reversed(LANES)), fontsize=9)
    ax.set_ylim(-0.7, len(LANES) - 0.3)
    ax.set_xlim(*xl)
    ax.grid(axis="x", color="#e6e6e6", lw=0.8)
    ax.set_axisbelow(True)
    for s in ("top", "right"):
        ax.spines[s].set_visible(False)
    ax.set_title(title, fontsize=10.5, loc="left")


def draw(ax, w, unit_us=False):
    k = 1000.0 if unit_us else 1.0  # ms -> us for zoom
    for a, b in pairs(w, "capture_start", "capture_done"):
        ax.barh(Y["Camera (1)"], (b - a) * k, left=a * k, height=0.5, color=C_CAM, alpha=0.55)
    for a, b in pairs(w, "flash_wr_start", "flash_wr_done"):
        ax.barh(Y["Flash (5)"], (b - a) * k, left=a * k, height=0.5, color=C_FL, alpha=0.8)
    rx = [t * k for t, n in w if n == "uart_cmd_rx"]
    ax.plot(rx, [Y["Console (3)"]] * len(rx), "|", color=C_CON, ms=10, mew=1.2)
    for t, n in w:
        x = t * k
        if n in ("mpu_int", "btn_b1_press", "pir_trig"):
            ax.plot(x, Y["ISR (EXTI)"], "v", color=C_ISR, ms=6)
        elif n == "mpu_handled":
            ax.plot(x, Y["Security (7)"], "o", color=C_AO, ms=5)
        elif n == "btn_b1_handled":
            ax.plot(x, Y["Buttons (9)"], "o", color=C_AO, ms=5)
        elif n in ("fsm_tamper", "fsm_motion"):
            ax.plot(x, Y["Lock (6)"], "D", color=C_LOCK, ms=6)
    # ISR -> AO links
    for src, dst, lane in (("mpu_int", "mpu_handled", "Security (7)"), ("btn_b1_press", "btn_b1_handled", "Buttons (9)")):
        for a, b in pairs(w, src, dst):
            ax.annotate("", xy=(b * k, Y[lane]), xytext=(a * k, Y["ISR (EXTI)"]),
                        arrowprops=dict(arrowstyle="->", color=C_ISR, lw=0.8, alpha=0.7))


# ---- fragment A: TAMPER, capture with 8 MPU interrupts and 2nd TAMPER inside
T0 = next(t for t, n in ev if n == "capture_start" and abs(t - 1267871655) < 5)
wA = window(T0, -40, 3100)
# ---- fragment B: B1 pressed during another capture
T1 = next(t for t, n in ev if n == "capture_start" and abs(t - 902192365) < 5)

fig = plt.figure(figsize=(13, 9.2))
gs = fig.add_gridspec(2, 2, height_ratios=[1.25, 1], hspace=0.42, wspace=0.22)

ax = fig.add_subplot(gs[0, :])
lane_axes(ax, "А. S3-qp: TAMPER → зйомка (2,05 с) → запис у W25Q64 (0,9 с); усередині зйомки — 8 переривань MPU, повторний TAMPER, команди UART", (-40, 3100))
draw(ax, wA)
ax.set_xlabel("час від capture_start, мс (DWT)", fontsize=9)
capA = pairs(wA, "capture_start", "capture_done")[0]
flA = pairs(wA, "flash_wr_start", "flash_wr_done")[0]
ax.text((capA[0] + capA[1]) / 2, Y["Camera (1)"] + 0.38, f"capture_start → capture_done: {capA[1]-capA[0]:.0f} мс (по лінії за крок)",
        ha="center", fontsize=8.5)
ax.text((flA[0] + flA[1]) / 2, Y["Flash (5)"] + 0.38, f"flash_wr: {flA[1]-flA[0]:.0f} мс", ha="center", fontsize=8.5)
nrx = sum(1 for t, n in wA if n == "uart_cmd_rx" and capA[0] <= t <= capA[1])
ax.text(capA[1] - 5, Y["Console (3)"] + 0.32, f"команд UART під час зйомки: {nrx}", ha="right", fontsize=8.5, color=C_CON)
ax.axvspan(1160, 1190, color="#ffe9a8", alpha=0.6, zorder=0)
ax.text(1175, Y["ISR (EXTI)"] + 0.45, "Б", ha="center", fontsize=10, weight="bold")

# ---- zoom B: MPU interrupts inside capture (us)
axb = fig.add_subplot(gs[1, 0])
wB = window(T0, 1160, 1190)
lane_axes(axb, "Б. Збільшено 1160–1190 мс: ISR MPU → Security посеред зйомки", (1160, 1190))
draw(axb, wB)
axb.set_xlabel("час від capture_start, мс", fontsize=9)
axb.axhspan(Y["Camera (1)"]-0.25, Y["Camera (1)"]+0.25, color=C_CAM, alpha=0.55)
axb.text(1189, Y["Camera (1)"]+0.32, "Camera: триває зйомка", ha="right", fontsize=8)
for a, b in pairs(wB, "mpu_int", "mpu_handled"):
    axb.text(b + 0.15, Y["Security (7)"] - 0.38, f"{(b-a)*1000:.0f} мкс", fontsize=8, color=C_AO)

# ---- zoom C: B1 during capture (us)
axc = fig.add_subplot(gs[1, 1])
wC = window(T1, 130, 142)
lane_axes(axc, "В. Інша зйомка: B1 натиснуто на 136-й мс зйомки", (130, 142))
draw(axc, wC)
axc.set_xlabel("час від capture_start, мс", fontsize=9)
axc.axhspan(Y["Camera (1)"]-0.25, Y["Camera (1)"]+0.25, color=C_CAM, alpha=0.55)
axc.text(141.8, Y["Camera (1)"]+0.32, "Camera: триває зйомка (усього 2005 мс)", ha="right", fontsize=8)
for a, b in pairs(wC, "btn_b1_press", "btn_b1_handled"):
    axc.text(b + 0.2, Y["Buttons (9)"] + 0.25, f"btn_b1_press → handled: {(b-a)*1000:.0f} мкс", fontsize=8.5, color=C_AO)

fig.text(0.01, 0.005,
         "Джерело: docs/metrics/M04_qp_745c88a/S3-qp_uart_raw.txt (прошивка 745c88a), мітки DWT EVT t_us, 96 МГц. "
         "Аналізатор не використовувався (скорочення M07); точність DWT — docs/metrics/dwt-vs-analyzer.md.\n"
         "▼ переривання (EXTI) · ● обробка в AO · ◆ подія Lock (fsm_tamper → CAPTURE_REQ) · | команда UART (Console) · "
         "сірий — вікно зйомки Camera (пріоритет 1, по лінії за крок), жовтий — запис кадру у Flash.",
         fontsize=8, color="#444")
fig.savefig(OUT, dpi=130, bbox_inches="tight")
print("ok", OUT)
