"""Turn the doorbell LCD's Debug-mode serial log into evaluation tables.

(No "#!/usr/bin/env python3" line on purpose: the Windows py launcher obeys it
and runs whichever python3 is first on PATH, which may lack pyserial.)

With Debug mode on (Settings > Debug > Overlay ON), the LCD prints one line per
recognition attempt, one line per FPS poll (~1 Hz) and the face list:

    [DEBUG] Attempt: expect=Alice got_id=2 conf=0.81 latency=1830ms -> correct accept | acc 14/15
    [DEBUG] Attempt: expect=Stranger -> timeout | acc 14/16
    [DEBUG] Perf: lcd=9.8 cam=10.1 det=6.2 enc=31ms
    [DEBUG] Face: id=2 name=Alice

Record one log file per test condition, then build the report:

    python tools/debug_report.py capture COM12 logs/normal.log
    python tools/debug_report.py capture COM12 logs/dim.log
    python tools/debug_report.py report logs/normal.log logs/dim.log --out report

Each file's name becomes its condition ("normal", "dim"). To name it yourself,
pass "Dim light=logs/dim.log". Globs such as logs/*.log are expanded here, so
they work in PowerShell too.

The report is rebuilt from the attempt lines themselves, so the LCD's own
counters (and "Reset Stats", and reboots) do not affect it. Output in --out:
  results.md    Markdown tables for the slides (test data, metrics, confusion
                matrix, confidence, speed)
  attempts.csv  one row per attempt
  outcomes.png  outcome mix per condition (needs matplotlib)

`capture` needs pyserial (pip install pyserial); the chart needs matplotlib.
Everything else is the standard library.
"""

import argparse
import csv
import glob
import math
import os
import re
import statistics
import sys
import time
from collections import Counter, OrderedDict

ATTEMPT_RE = re.compile(
    r"\[DEBUG\] Attempt: expect=(?P<expect>.*?) got_id=(?P<id>-?\d+) "
    r"conf=(?P<conf>-?[\d.]+) latency=(?P<lat>\d+)ms -> (?P<outcome>[a-z ]+?) \|"
)
TIMEOUT_RE = re.compile(r"\[DEBUG\] Attempt: expect=(?P<expect>.*?) -> timeout \|")
FACE_RE = re.compile(r"\[DEBUG\] Face: id=(?P<id>-?\d+) name=(?P<name>.*?)\s*$")
PERF_RE = re.compile(
    r"\[DEBUG\] Perf: lcd=(?P<lcd>[\d.]+) cam=(?P<cam>[\d.]+) "
    r"det=(?P<det>[\d.]+) enc=(?P<enc>\d+)ms"
)

# Labels the firmware uses for the Expect setting (see debug_stats.cpp)
UNSET_LABEL = "Not set"
STRANGER_LABEL = "Stranger"

CORRECT = ("correct accept", "correct reject")
FAILURES = ("false reject", "wrong person", "false accept", "timeout")
OUTCOMES = CORRECT + FAILURES


class Attempt:
    __slots__ = ("condition", "index", "expected", "got_id", "got", "confidence",
                 "latency_ms", "outcome")

    def __init__(self, **fields):
        for name in self.__slots__:
            setattr(self, name, fields.get(name))

    @property
    def is_stranger_test(self):
        return self.expected == STRANGER_LABEL

    @property
    def correct(self):
        return self.outcome in CORRECT


# ---------------------------------------------------------------------------
# Parsing
# ---------------------------------------------------------------------------

def read_face_names(paths):
    """Face id -> name from every log, so a log recorded without opening the
    Debug screen (which is what prints the face list) still gets names."""
    names = {}
    for path in paths:
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            for line in f:
                m = FACE_RE.search(line)
                if m:
                    face_id = int(m.group("id"))
                    names[face_id] = m.group("name") or "ID %d" % face_id
    return names


def parse_log(path, condition, known_names=None):
    """Return (attempts, perf_samples, unlabeled_count) for one log file."""
    attempts, perf = [], []
    unlabeled = 0
    # face id -> name: names from all logs, updated by this log's own face lists
    names = dict(known_names or {})

    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            m = FACE_RE.search(line)
            if m:
                face_id = int(m.group("id"))
                names[face_id] = m.group("name") or "ID %d" % face_id
                continue

            m = PERF_RE.search(line)
            if m:
                perf.append({k: float(v) for k, v in m.groupdict().items()})
                continue

            m = ATTEMPT_RE.search(line)
            if m:
                expected = m.group("expect")
                if expected == UNSET_LABEL:
                    unlabeled += 1
                    continue
                got_id = int(m.group("id"))
                got = "Unknown" if got_id < 0 else names.get(got_id, "ID %d" % got_id)
                # The camera only reports a similarity when it finds a match;
                # an Unknown answer arrives as 0.00, which is not a real score.
                confidence = float(m.group("conf")) if got_id >= 0 else None
                attempts.append(Attempt(
                    condition=condition, index=len(attempts) + 1, expected=expected,
                    got_id=got_id, got=got, confidence=confidence,
                    latency_ms=int(m.group("lat")) or None, outcome=m.group("outcome")))
                continue

            m = TIMEOUT_RE.search(line)
            if m:
                expected = m.group("expect")
                if expected == UNSET_LABEL:
                    unlabeled += 1
                    continue
                attempts.append(Attempt(
                    condition=condition, index=len(attempts) + 1, expected=expected,
                    got_id=None, got="Timeout", confidence=None, latency_ms=None,
                    outcome="timeout"))

    return attempts, perf, unlabeled


def expand_inputs(specs):
    """Turn "path", "glob" or "Condition=path" into an ordered {condition: [paths]}."""
    conditions = OrderedDict()
    for spec in specs:
        label = None
        if "=" in spec and not os.path.exists(spec):
            label, spec = spec.split("=", 1)
        paths = sorted(glob.glob(spec)) or [spec]
        for path in paths:
            if not os.path.isfile(path):
                sys.exit("No such log file: %s" % path)
            name = label or os.path.splitext(os.path.basename(path))[0]
            conditions.setdefault(name, []).append(path)
    return conditions


# ---------------------------------------------------------------------------
# Statistics
# ---------------------------------------------------------------------------

def wilson(successes, n, z=1.96):
    """95% Wilson score interval for a proportion, as (low, high)."""
    if n == 0:
        return None
    p = successes / n
    denom = 1 + z * z / n
    centre = (p + z * z / (2 * n)) / denom
    half = z * math.sqrt(p * (1 - p) / n + z * z / (4 * n * n)) / denom
    return max(0.0, centre - half), min(1.0, centre + half)


def percentile(values, pct):
    """Nearest-rank percentile of a non-empty list."""
    ordered = sorted(values)
    rank = max(1, math.ceil(pct / 100 * len(ordered)))
    return ordered[rank - 1]


def summarize(attempts):
    counts = Counter(a.outcome for a in attempts)
    genuine = [a for a in attempts if not a.is_stranger_test]
    strangers = [a for a in attempts if a.is_stranger_test]
    latencies = [a.latency_ms for a in attempts if a.latency_ms]
    return {
        "n": len(attempts),
        "genuine": len(genuine),
        "strangers": len(strangers),
        "people": sorted({a.expected for a in genuine}),
        "counts": counts,
        "correct": counts["correct accept"] + counts["correct reject"],
        "genuine_timeouts": sum(1 for a in genuine if a.outcome == "timeout"),
        "latencies": latencies,
    }


def fmt_rate(num, den):
    if den == 0:
        return "n/a"
    return "%.1f%% (%d/%d)" % (100.0 * num / den, num, den)


def fmt_ci(num, den):
    ci = wilson(num, den)
    if ci is None:
        return "n/a"
    return "%.1f-%.1f%%" % (100 * ci[0], 100 * ci[1])


def fmt_ms(values, fn):
    return "%.0f ms" % fn(values) if values else "n/a"


def fmt_mean_sd(values, digits=1):
    if not values:
        return "n/a"
    mean = statistics.mean(values)
    sd = statistics.stdev(values) if len(values) > 1 else 0.0
    return "%.*f ± %.*f" % (digits, mean, digits, sd)


# ---------------------------------------------------------------------------
# Report
# ---------------------------------------------------------------------------

def md_table(header, rows):
    lines = ["| " + " | ".join(header) + " |",
             "|" + "|".join("---" for _ in header) + "|"]
    lines += ["| " + " | ".join(str(c) for c in row) + " |" for row in rows]
    return "\n".join(lines)


def build_markdown(by_condition, perf_by_condition, unlabeled):
    all_attempts = [a for atts in by_condition.values() for a in atts]
    groups = list(by_condition.items())
    if len(groups) > 1:
        groups.append(("All", all_attempts))
    summaries = [(name, summarize(atts)) for name, atts in groups]
    out = ["# Doorbell face recognition - evaluation results", ""]

    # 1. Test data
    out += ["## Test data", ""]
    rows = []
    for name, s in summaries:
        rows.append([name, len(s["people"]), s["genuine"], s["strangers"], s["n"]])
    out.append(md_table(
        ["Condition", "Enrolled people tested", "Enrolled-person attempts",
         "Stranger attempts", "Total attempts"], rows))
    people = summarize(all_attempts)["people"]
    out += ["", "People tested: %s." % (", ".join(people) or "none")]
    if unlabeled:
        out.append("Skipped %d attempts made with Expect = \"Not set\"." % unlabeled)
    out.append("")

    # 2. Metrics
    out += ["## Recognition metrics", ""]
    metric_rows = [
        ("Accuracy (all attempts)",
         lambda s: fmt_rate(s["correct"], s["n"])),
        ("Accuracy 95% confidence interval",
         lambda s: fmt_ci(s["correct"], s["n"])),
        ("Recognition rate (enrolled person named correctly)",
         lambda s: fmt_rate(s["counts"]["correct accept"], s["genuine"])),
        ("False reject rate (enrolled shown as Unknown)",
         lambda s: fmt_rate(s["counts"]["false reject"], s["genuine"])),
        ("Wrong-person rate",
         lambda s: fmt_rate(s["counts"]["wrong person"], s["genuine"])),
        ("False accept rate (stranger given a name)",
         lambda s: fmt_rate(s["counts"]["false accept"], s["strangers"])),
        ("Correct reject rate (stranger shown as Unknown)",
         lambda s: fmt_rate(s["counts"]["correct reject"], s["strangers"])),
        ("Timeout rate (no result in 10 s)",
         lambda s: fmt_rate(s["counts"]["timeout"], s["n"])),
        ("Mean latency", lambda s: fmt_ms(s["latencies"], statistics.mean)),
        ("Median latency", lambda s: fmt_ms(s["latencies"], statistics.median)),
        ("95th percentile latency",
         lambda s: fmt_ms(s["latencies"], lambda v: percentile(v, 95))),
    ]
    out.append(md_table(["Metric"] + [name for name, _ in summaries],
                        [[label] + [fn(s) for _, s in summaries] for label, fn in metric_rows]))
    out += ["", "Latency runs from the recognize command to the result and leaves out "
                "timeouts.", ""]

    # 3. Outcome counts
    out += ["## Outcome counts", ""]
    out.append(md_table(["Condition"] + [o.capitalize() for o in OUTCOMES] + ["Total"],
                        [[name] + [s["counts"][o] for o in OUTCOMES] + [s["n"]]
                         for name, s in summaries]))
    out.append("")

    # 4. Confusion matrix
    out += ["## Confusion matrix (all conditions)", "",
            "Rows are who stood at the door; columns are what the system answered.", ""]
    expected_labels = people + ([STRANGER_LABEL] if any(a.is_stranger_test for a in all_attempts) else [])
    answered = sorted({a.got for a in all_attempts} - {"Unknown", "Timeout"})
    columns = answered + ["Unknown", "Timeout"]
    pairs = Counter((a.expected, a.got) for a in all_attempts)
    out.append(md_table(["Expected \\ Answered"] + columns + ["Total"],
                        [[exp] + [pairs[(exp, col)] or "" for col in columns]
                         + [sum(pairs[(exp, col)] for col in columns)]
                         for exp in expected_labels]))
    out.append("")

    # 5. Confidence
    out += ["## Confidence by outcome", "",
            "The similarity score the camera reported with each named answer. "
            "Unknown answers carry no score, so rejects are not listed.", ""]
    rows = []
    for outcome in OUTCOMES:
        values = [a.confidence for a in all_attempts
                  if a.outcome == outcome and a.confidence is not None]
        if values:
            rows.append([outcome.capitalize(), len(values), "%.2f" % statistics.mean(values),
                         "%.2f" % min(values), "%.2f" % max(values)])
    out.append(md_table(["Outcome", "Attempts", "Mean", "Min", "Max"], rows) if rows
               else "No answered attempts.")
    out.append("")

    # 6. Speed
    out += ["## Speed (mean ± standard deviation)", ""]
    rows = []
    for name, samples in perf_by_condition.items():
        # Polls taken while the camera was stopped would drag every mean to 0
        live = [p for p in samples if p["cam"] > 0]
        rows.append([name, len(live),
                     fmt_mean_sd([p["lcd"] for p in live]),
                     fmt_mean_sd([p["cam"] for p in live]),
                     fmt_mean_sd([p["det"] for p in live]),
                     fmt_mean_sd([p["enc"] for p in live], 0)])
    if any(r[1] for r in rows):
        out.append(md_table(["Condition", "Samples (1/s)", "LCD display FPS",
                             "Camera send FPS", "Face detection FPS", "JPEG encode (ms)"], rows))
        out += ["", "Only samples taken while the camera was streaming are counted. "
                    "The web dashboard's FPS is read from its LIVE badge."]
    else:
        out.append("No Perf lines with the camera streaming were found.")
    out.append("")
    return "\n".join(out)


def write_csv(path, attempts):
    with open(path, "w", newline="", encoding="utf-8") as f:
        writer = csv.writer(f)
        writer.writerow(["condition", "attempt", "expected", "answered", "answered_id",
                         "confidence", "latency_ms", "outcome", "correct"])
        for a in attempts:
            writer.writerow([a.condition, a.index, a.expected, a.got,
                             "" if a.got_id is None else a.got_id,
                             "" if a.confidence is None else "%.2f" % a.confidence,
                             a.latency_ms or "", a.outcome, int(a.correct)])


def write_chart(path, by_condition):
    """Horizontal 100% stacked bars: the outcome mix of each condition."""
    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        return False

    # Categorical slots 1-5 of the validated default palette, in fixed order.
    # Three are below 3:1 on white, so every segment wide enough carries a
    # label and the tables in results.md give the exact numbers.
    series = [
        ("Correct", CORRECT, "#2a78d6"),
        ("False reject", ("false reject",), "#eb6834"),
        ("Wrong person", ("wrong person",), "#1baf7a"),
        ("False accept", ("false accept",), "#eda100"),
        ("Timeout", ("timeout",), "#e87ba4"),
    ]
    surface, ink, ink_2 = "#fcfcfb", "#0b0b0b", "#52514e"

    names = [n for n, atts in by_condition.items() if atts]
    if not names:
        return False
    names = names[::-1]  # first condition at the top
    totals = [len(by_condition[n]) for n in names]

    fig, ax = plt.subplots(figsize=(8, 0.6 * len(names) + 1.6), dpi=200)
    fig.patch.set_facecolor(surface)
    ax.set_facecolor(surface)
    left = [0.0] * len(names)
    for label, outcomes, colour in series:
        shares = [100.0 * sum(1 for a in by_condition[n] if a.outcome in outcomes) / t
                  for n, t in zip(names, totals)]
        ax.barh(names, shares, left=left, height=0.6, color=colour, label=label,
                edgecolor=surface, linewidth=2)
        for y, (x0, share) in enumerate(zip(left, shares)):
            if share >= 7:
                ax.text(x0 + share / 2, y, "%.0f%%" % share, ha="center", va="center",
                        fontsize=8, color=ink)
        left = [l + s for l, s in zip(left, shares)]

    for y, total in enumerate(totals):
        ax.text(101, y, "n=%d" % total, va="center", fontsize=8, color=ink_2)
    ax.set_xlim(0, 108)
    ax.set_xticks([0, 25, 50, 75, 100])
    ax.set_xticklabels(["0%", "25%", "50%", "75%", "100%"])
    ax.tick_params(colors=ink_2, labelsize=8, length=0)
    ax.tick_params(axis="y", labelcolor=ink, labelsize=9)
    for spine in ax.spines.values():
        spine.set_visible(False)
    ax.set_title("Recognition outcome by test condition", loc="left", fontsize=11,
                 color=ink, pad=28)
    ax.legend(loc="lower left", bbox_to_anchor=(0, 1.0), ncol=len(series), frameon=False,
              fontsize=8, labelcolor=ink, handlelength=1, handleheight=1, borderaxespad=0.2)
    fig.tight_layout()
    fig.savefig(path, facecolor=surface)
    plt.close(fig)
    return True


def cmd_report(args):
    conditions = expand_inputs(args.logs)
    by_condition, perf_by_condition = OrderedDict(), OrderedDict()
    unlabeled = 0
    known_names = read_face_names(p for paths in conditions.values() for p in paths)
    for name, paths in conditions.items():
        by_condition[name], perf_by_condition[name] = [], []
        for path in paths:
            attempts, perf, skipped = parse_log(path, name, known_names)
            by_condition[name].extend(attempts)
            perf_by_condition[name].extend(perf)
            unlabeled += skipped
        for i, a in enumerate(by_condition[name], 1):
            a.index = i

    all_attempts = [a for atts in by_condition.values() for a in atts]
    if not all_attempts and not any(perf_by_condition.values()):
        sys.exit("No [DEBUG] Attempt or Perf lines found. Was Debug mode on, and Expect set?")

    os.makedirs(args.out, exist_ok=True)
    markdown = build_markdown(by_condition, perf_by_condition, unlabeled)
    md_path = os.path.join(args.out, "results.md")
    with open(md_path, "w", encoding="utf-8") as f:
        f.write(markdown)
    csv_path = os.path.join(args.out, "attempts.csv")
    write_csv(csv_path, all_attempts)
    chart_path = os.path.join(args.out, "outcomes.png")
    charted = bool(all_attempts) and write_chart(chart_path, by_condition)

    print(markdown)
    print("Wrote %s and %s" % (md_path, csv_path))
    if charted:
        print("Wrote %s" % chart_path)
    elif all_attempts:
        print("Skipped the chart: install matplotlib for outcomes.png")


# ---------------------------------------------------------------------------
# Capture
# ---------------------------------------------------------------------------

def cmd_capture(args):
    try:
        import serial
    except ImportError:
        sys.exit("capture needs pyserial: pip install pyserial")

    port = serial.Serial()
    port.port = args.port
    port.baudrate = args.baud
    port.timeout = 0.5
    # Leave DTR/RTS released so opening the port does not reset the board
    port.dtr = False
    port.rts = False
    try:
        port.open()
    except serial.SerialException as e:
        sys.exit("Could not open %s (%s). Check the port number and close any other "
                 "serial monitor using it." % (args.port, e))

    os.makedirs(os.path.dirname(os.path.abspath(args.log)), exist_ok=True)
    attempts = correct = link_errors = 0
    print("Logging %s to %s - Ctrl+C to stop." % (args.port, args.log))
    with open(args.log, "a", encoding="utf-8", newline="\n") as log:
        log.write("# capture started %s\n" % time.strftime("%Y-%m-%d %H:%M:%S"))
        pending = b""
        try:
            while True:
                pending += port.read(port.in_waiting or 1)
                while b"\n" in pending:
                    raw, pending = pending.split(b"\n", 1)
                    line = raw.decode("utf-8", errors="replace").rstrip("\r")
                    log.write(line + "\n")
                    log.flush()
                    if "[DEBUG] Attempt:" in line and "expect=%s " % UNSET_LABEL not in line:
                        attempts += 1
                        correct += any(o in line for o in CORRECT)
                        print("#%d  %s" % (attempts, line.split("[DEBUG] Attempt: ", 1)[1]))
                    elif "[DEBUG]" in line and "[DEBUG] Perf:" not in line:
                        print(line[line.index("[DEBUG]"):])
                    elif "JSON parse error" in line or "No pong response" in line:
                        # Camera link trouble: corrupted messages or lost replies
                        link_errors += 1
                        print("!! LINK: %s" % line.strip())
        except KeyboardInterrupt:
            pass
        finally:
            port.close()
    print("Stopped. %d labeled attempts in this capture, %d correct, %d camera link errors."
          % (attempts, correct, link_errors))


def main():
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(errors="replace")

    parser = argparse.ArgumentParser(
        description="Doorbell LCD Debug-mode log to evaluation tables.",
        formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)

    cap = sub.add_parser("capture", help="Record the LCD's serial output to a log file")
    cap.add_argument("port", help="Serial port of the LCD, e.g. COM12")
    cap.add_argument("log", help="Log file to append to; its name becomes the condition")
    cap.add_argument("--baud", type=int, default=115200)
    cap.set_defaults(func=cmd_capture)

    rep = sub.add_parser("report", help="Build tables and a chart from log files")
    rep.add_argument("logs", nargs="+",
                     help='Log files or globs; "Condition=path" sets the condition name')
    rep.add_argument("--out", default="report", help="Output folder (default: report)")
    rep.set_defaults(func=cmd_report)

    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
