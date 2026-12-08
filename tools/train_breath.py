# /// script
# requires-python = ">=3.10"
# dependencies = ["scikit-learn", "numpy"]
# ///
"""Train the breath-validity decision tree and export it as a C header for the ESP32.

Pulls labelled blows (valid_breath / invalid) from Firestore with the device account in
include/secrets.h, compares against the rule-based baseline on a time split, then fits the
final tree on all data and writes include/breath_model.h.

    uv run tools/train_breath.py --window 60
"""
import argparse, json, re, statistics as st, urllib.request
from pathlib import Path
import numpy as np
from sklearn.tree import DecisionTreeClassifier, export_text

# Same order as the firmware's feature array. Pre-blow humidity is left out on purpose:
# it tracks how damp the box was during each recording session, not the kind of blow.
FEATURES = ["air", "mic_mean", "mic_max", "rh_rise", "t_rise", "mq_up", "mq_down",
            "onset", "longest_run", "bursts", "mic_std"]
BASE_FEATURES = 7  # the first 7: totals only, no timing; used for the comparison
MIC_BLOW_LEVEL = 0.15  # config.h: a sample counts as "air moving" at or above this


def pull(secrets: Path) -> list[dict]:
    sec = secrets.read_text()
    get = lambda k: re.search(r'#define\s+%s\s+"([^"]*)"' % k, sec).group(1)
    key, proj = get("FIREBASE_API_KEY"), get("FIREBASE_PROJECT_ID")

    def post(url: str, body: dict, tok: str | None = None):
        h = {"Content-Type": "application/json"} | ({"Authorization": "Bearer " + tok} if tok else {})
        return json.load(urllib.request.urlopen(urllib.request.Request(url, json.dumps(body).encode(), h)))

    tok = post(f"https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key={key}",
               {"email": get("FIREBASE_EMAIL"), "password": get("FIREBASE_PASSWORD"), "returnSecureToken": True})["idToken"]
    rows = post(f"https://firestore.googleapis.com/v1/projects/{proj}/databases/(default)/documents:runQuery",
                {"structuredQuery": {"from": [{"collectionId": "blows"}]}}, tok)

    def val(v: dict):
        if "mapValue" in v: return {k: val(x) for k, x in v["mapValue"].get("fields", {}).items()}
        if "arrayValue" in v: return [val(x) for x in v["arrayValue"].get("values", [])]
        for t in ("doubleValue", "integerValue"):
            if t in v: return float(v[t])
        return next((v[t] for t in ("stringValue", "booleanValue") if t in v), None)

    docs = [{k: val(x) for k, x in r["document"]["fields"].items()} for r in rows if "document" in r]
    # "invalid_<kind>" (e.g. invalid_fan) keeps the kind of fake; all of them train as invalid.
    return sorted((d for d in docs if d.get("label", "") == "valid_breath" or d.get("label", "").startswith("invalid")),
                  key=lambda d: d["started_at"])


def features(samples: list[dict]) -> list[float]:
    """Must match breathFeatures() in the firmware."""
    rh = [x["rh_pct"] for x in samples if x["rh_pct"] is not None]
    t = [x["temp_c"] for x in samples if x["temp_c"] is not None]
    mq = [x["mq3_raw"] for x in samples]
    mic = [x["mic_rms"] for x in samples]
    base = st.mean(mq[:5])
    on = [m >= MIC_BLOW_LEVEL for m in mic]
    # Shape of the mic signal over time (10 values a second):
    onset = next((i for i, v in enumerate(on) if v), len(on))       # samples until air first seen
    runs, cur = [], 0
    for v in on:
        cur = cur + 1 if v else 0
        runs.append(cur)
    bursts = sum(1 for a, b in zip([False] + on, on) if b and not a)  # separate puffs
    return [sum(on), st.mean(mic), max(mic),
            max(rh) - rh[0] if rh else 0.0, max(t) - t[0] if t else 0.0, max(mq) - base, base - min(mq),
            onset, max(runs), bursts, st.pstdev(mic)]


def time_split(labels: list[str]) -> np.ndarray:
    """Oldest 70% of each label (each kind of fake separately) trains, newest 30% tests,
    so every kind of fake appears in both train and test."""
    train = np.zeros(len(labels), bool)
    for lab in set(labels):
        idx = [i for i, l in enumerate(labels) if l == lab]
        train[idx[: int(len(idx) * 0.7)]] = True
    return train


def balance_weights(labels: list[str]) -> np.ndarray:
    """valid_breath and invalid weigh the same in total, and inside invalid every kind of
    fake (invalid, invalid_fan, ...) weighs the same, however many rounds each has."""
    kinds = sorted({l for l in labels if l != "valid_breath"})
    counts = {l: labels.count(l) for l in set(labels)}
    share = {l: 0.5 if l == "valid_breath" else 0.5 / len(kinds) for l in counts}
    w = np.array([share[l] / counts[l] for l in labels])
    return w * len(labels) / w.sum()


def score(name: str, pred: np.ndarray, y: np.ndarray, kinds: list[str] | None = None) -> float:
    acc = (pred == y).mean()
    print(f"  {name:34} acc {acc:5.0%} | real passed {int(((pred == 1) & (y == 1)).sum())}/{int((y == 1).sum())}"
          f" | fakes caught {int(((pred == 0) & (y == 0)).sum())}/{int((y == 0).sum())}")
    for k in sorted({k for k in kinds or [] if k != "valid_breath"}):
        m = np.array([x == k for x in kinds])
        print(f"  {'':34}   {k}: caught {int((pred[m] == 0).sum())}/{int(m.sum())}")
    return acc


def to_c(tree: DecisionTreeClassifier, window: int, n: int, acc: float, base_acc: float) -> str:
    t = tree.tree_
    def node(i: int, ind: str) -> str:
        if t.children_left[i] == -1:
            v = t.value[i][0]; p = v[1] / v.sum()
            return f"{ind}return {p:.4f}f;\n"
        return (f"{ind}if (f[{t.feature[i]}] <= {t.threshold[i]:.6f}f) {{  // {FEATURES[t.feature[i]]}\n"
                + node(t.children_left[i], ind + "  ") + f"{ind}}} else {{\n"
                + node(t.children_right[i], ind + "  ") + f"{ind}}}\n")
    order = "\n".join(f"//   f[{i}] {k}" for i, k in enumerate(FEATURES))
    return f"""// Generated by tools/train_breath.py. Do not edit by hand; retrain instead.
// Breath-validity decision tree: returns P(valid_breath) from features of one blow.
// Trained on {n} labelled blows, window {window} samples ({window / 10:.0f} s at 10 Hz).
// Held-out (time split) accuracy: tree {acc:.0%}, rule baseline {base_acc:.0%}.
// Feature order:
{order}
#pragma once

#define BREATH_MODEL_WINDOW {window}
#define BREATH_MODEL_FEATURES {len(FEATURES)}
#define BREATH_MODEL_TEST_ACCURACY {acc:.4f}f  // held-out, time split

static inline float breathModelPredict(const float* f) {{
{node(0, "  ")}}}
"""


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--secrets", type=Path, default=Path("include/secrets.h"))
    ap.add_argument("--data", type=Path, help="cached blows JSON (skips Firestore)")
    ap.add_argument("--save-data", type=Path, default=Path("tools/data/blows_labelled.json"))
    ap.add_argument("--window", type=int, default=60, help="samples per blow used (10 per second)")
    ap.add_argument("--depth", type=int, default=3)
    ap.add_argument("--out", type=Path, default=Path("include/breath_model.h"))
    a = ap.parse_args()

    blows = json.loads(a.data.read_text()) if a.data else pull(a.secrets)
    if not a.data:
        a.save_data.parent.mkdir(parents=True, exist_ok=True)
        a.save_data.write_text(json.dumps(blows))
    X = np.array([features(b["samples"][: a.window]) for b in blows])
    y = np.array([b["label"] == "valid_breath" for b in blows], int)
    labels = [b["label"] for b in blows]
    tr = time_split(labels)
    w = balance_weights(labels)
    print(f"{len(y)} blows, window {a.window} samples; train {tr.sum()}, test {(~tr).sum()}")
    for lab in sorted(set(labels)):
        n = labels.count(lab)
        print(f"  {lab:14} {n:3} rounds, weight per round {w[labels.index(lab)]:.2f}, total weight {w[labels.index(lab)] * n:.0f}")

    test_kinds = [l for l, t in zip(labels, tr) if not t]
    air = X[:, 0]
    wtr = balance_weights([l for l, t in zip(labels, tr) if t])
    th = max(range(a.window + 1), key=lambda t: (((air[tr] >= t) == y[tr]) * wtr).sum())
    base_acc = score(f"Baseline rule: air >= {th}", (air[~tr] >= th).astype(int), y[~tr], test_kinds)
    old = DecisionTreeClassifier(max_depth=a.depth, min_samples_leaf=3, random_state=0)
    old.fit(X[tr][:, :BASE_FEATURES], y[tr], sample_weight=balance_weights([l for l, t in zip(labels, tr) if t]))
    score(f"Tree, totals only ({BASE_FEATURES} feat.)", old.predict(X[~tr][:, :BASE_FEATURES]), y[~tr], test_kinds)
    dt = DecisionTreeClassifier(max_depth=a.depth, min_samples_leaf=3, random_state=0)
    dt.fit(X[tr], y[tr], sample_weight=balance_weights([l for l, t in zip(labels, tr) if t]))
    acc = score(f"Tree, + mic timing ({len(FEATURES)} feat.)", dt.predict(X[~tr]), y[~tr], test_kinds)
    # Per-class view of the new timing features (median, train + test).
    for k in FEATURES[BASE_FEATURES:]:
        i = FEATURES.index(k)
        print(f"    {k:12} valid median {np.median(X[y == 1, i]):6.2f} | invalid median {np.median(X[y == 0, i]):6.2f}")

    final = DecisionTreeClassifier(max_depth=a.depth, min_samples_leaf=3, random_state=0).fit(X, y, sample_weight=w)
    print("\nFinal tree (all data):\n" + export_text(final, feature_names=FEATURES))
    print("importance:", {k: round(float(v), 2) for k, v in zip(FEATURES, final.feature_importances_) if v > 0})
    a.out.write_text(to_c(final, a.window, len(y), acc, base_acc))
    print(f"wrote {a.out}")


if __name__ == "__main__":
    main()
