import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import Circle

pos = {
 "WA": (-3.2, 2.6), "BA": (4.6, 2.6),
 "p": (0.2, 3.3), "q": (1.6, 3.3),
 "t1": (-2.1, 4.6), "f1": (-0.8, 5.2), "f2": (0.6, 5.2), "f3": (2.0, 5.2), "t2": (3.3, 4.6),
 "y": (-1.4, 0.0), "z1": (-2.5, 0.9), "z2": (-2.5, -0.9),
 "q1": (0.0, 0.0), "q2": (2.0, 0.0), "e1": (1.0, 1.0), "e2": (1.0, -1.0), "x": (1.0, -2.4),
}
edges = [("x","q1"),("x","q2"),("y","q1"),("y","z1"),("y","z2"),("y","WA"),("q1","q2"),("q1","e1"),("q2","e1"),
 ("q1","e2"),("q2","e2"),("p","q"),("p","WA"),("q","BA"),("f1","f2"),("f2","f3"),("f1","t1"),("f3","t2"),("t1","WA"),("t2","BA")]
start = {"WA":"o","BA":"x","q1":"X","q2":"X","e1":"X","e2":"X","q":"O","f1":"X","f2":"X","f3":"X"}

def draw(ax, colours, title, labels=None, note=None):
    for a, b in edges:
        (x1, y1), (x2, y2) = pos[a], pos[b]
        ax.plot([x1, x2], [y1, y2], color="#8a7a5a", lw=1.6, zorder=1)
    for v, (x, y) in pos.items():
        c = colours.get(v, ".")
        big = v in ("WA", "BA")
        r = 0.42 if big else 0.32
        if c in "Xx":
            ax.add_patch(Circle((x, y), r, color="#1f1f1f", zorder=3))
        elif c in "Oo":
            ax.add_patch(Circle((x, y), r, facecolor="#f4f4f0", edgecolor="#1f1f1f", lw=1.2, zorder=3))
        else:
            ax.add_patch(Circle((x, y), 0.09, color="#8a7a5a", zorder=3))
        if c in "xo":  # immortal: a red ring
            ax.add_patch(Circle((x, y), r + 0.09, fill=False, edgecolor="#c0392b", lw=2.4, zorder=4))
        tc = "white" if c in "Xx" else "#333333"
        name_y = y if c != "." else y + 0.3
        ax.text(x, name_y, v, ha="center", va="center", fontsize=8 if not big else 9, color=tc if c != "." else "#555555", zorder=5)
        if labels and v in labels:
            ax.text(x + 0.38, y + 0.36, labels[v], ha="left", va="bottom", fontsize=9, color="#1a5fb4", fontweight="bold", zorder=6)
    ax.set_title(title, fontsize=11)
    if note:
        ax.text(0.5, -0.02, note, transform=ax.transAxes, ha="center", va="top", fontsize=9, color="#333333", wrap=True)
    ax.set_xlim(-4, 5.4); ax.set_ylim(-3.1, 6.0); ax.set_aspect("equal"); ax.axis("off")

fig, axs = plt.subplots(1, 3, figsize=(18, 7.2))
fig.patch.set_facecolor("#e8d7a8")
for ax in axs: ax.set_facecolor("#e8d7a8")
draw(axs[0], start, "(a) The real game, white to move",
     note="Komi -4.5 or -3.5: draw.\nWhite must play y (black y lives with eyes z1, z2); y puts the blob in atari at x.\nNo hole: black has no ko threat, white has one (t1).")
s2 = dict(start); s2["x"] = "o"
draw(axs[1], s2, "(b) The same with an immortal white stone on x",
     note="x captures nothing: the blob still has liberty y.\nBut now white's forced y captures the blob.")
s3 = dict(s2); s3["y"] = "O"
for v in ("q1","q2","e1","e2"): s3.pop(v)
lab = {"y": "1", "p": "2, 8", "t1": "3", "t2": "4", "q": "5, 10", "q1": "6", "q2": "7"}
draw(axs[2], s3, "(c) After 1 W y in (b): the hole is open",
     labels=lab,
     note="2 B p takes the ko   3 W t1 threat   4 B t2   5 W q retakes   6 B q1 hole threat\n7 W q2   8 B p retakes   9 W has no threat left (pass)   10 B q connects: black wins.")
fig.text(0.5, 0.98, "Immortal stone lemma, no immediate capture: a counterexample (graph_go, exact)", ha="center", va="top", fontsize=14)
fig.text(0.5, 0.025, "Black = black stone, white = white stone, small dot = empty point, red ring = immortal. Blue numbers: the solver's line.", ha="center", fontsize=9, color="#333333")
plt.savefig("/home/claude/w/render/immortal_counterexample.png", dpi=110, facecolor=fig.get_facecolor(), bbox_inches="tight")
print("ok")
