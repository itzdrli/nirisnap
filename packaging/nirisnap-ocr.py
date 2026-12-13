#!/usr/bin/env python3
"""Offline Chinese+English OCR helper for Nirisnap using RapidOCR (PP-OCRv4)."""

from __future__ import annotations

import os
import sys
import warnings

os.environ.setdefault("OMP_NUM_THREADS", "2")
warnings.filterwarnings("ignore")


def _is_cjk(ch: str) -> bool:
    code = ord(ch)
    return (
        0x4E00 <= code <= 0x9FFF
        or 0x3400 <= code <= 0x4DBF
        or 0x3000 <= code <= 0x303F
        or 0xFF00 <= code <= 0xFFEF
    )


def _join_line_segments(segments: list[tuple[float, float, float, str]]) -> str:
    """Join left-to-right segments on the same visual line with smart spacing."""
    segments.sort(key=lambda item: item[0])
    out: list[str] = []
    prev_right = None
    prev_text = ""
    for left, right, height, text in segments:
        text = text.strip()
        if not text:
            continue
        if prev_right is not None and prev_text:
            gap = left - prev_right
            last_ch = prev_text[-1]
            first_ch = text[0]
            need_space = False
            if gap > max(6.0, height * 0.45):
                need_space = True
            elif not _is_cjk(last_ch) and not _is_cjk(first_ch):
                if last_ch.isalnum() and first_ch.isalnum():
                    need_space = True
                elif gap > height * 0.18:
                    need_space = True
            if need_space:
                out.append(" ")
        out.append(text)
        prev_right = right
        prev_text = text
    return "".join(out)


def _format_results(results: list) -> str:
    items: list[tuple[float, float, float, float, float, str]] = []
    for entry in results:
        if not entry or len(entry) < 2:
            continue
        box, text = entry[0], str(entry[1]).strip()
        if not text:
            continue
        xs = [float(pt[0]) for pt in box]
        ys = [float(pt[1]) for pt in box]
        left, right = min(xs), max(xs)
        top, bottom = min(ys), max(ys)
        height = max(1.0, bottom - top)
        cy = (top + bottom) * 0.5
        items.append((cy, left, right, top, height, text))

    if not items:
        return ""

    items.sort(key=lambda it: (it[0], it[1]))
    lines: list[dict] = []
    for cy, left, right, top, height, text in items:
        placed = False
        for line in lines:
            tolerance = max(6.0, min(line["avg_h"], height) * 0.55)
            if abs(cy - line["cy"]) <= tolerance:
                line["segments"].append((left, right, height, text))
                n = len(line["segments"])
                line["cy"] = (line["cy"] * (n - 1) + cy) / n
                line["avg_h"] = (line["avg_h"] * (n - 1) + height) / n
                placed = True
                break
        if not placed:
            lines.append(
                {
                    "cy": cy,
                    "avg_h": height,
                    "segments": [(left, right, height, text)],
                }
            )

    lines.sort(key=lambda ln: ln["cy"])
    rendered = [_join_line_segments(ln["segments"]) for ln in lines]
    return "\n".join(line for line in rendered if line)


def main() -> int:
    payload = sys.stdin.buffer.read()
    if not payload:
        print("Empty image input", file=sys.stderr)
        return 1

    try:
        import cv2
        import numpy as np
        from rapidocr_onnxruntime import RapidOCR
    except Exception as exc:  # pragma: no cover
        print(f"RapidOCR import failed: {exc}", file=sys.stderr)
        return 2

    arr = np.frombuffer(payload, dtype=np.uint8)
    img = cv2.imdecode(arr, cv2.IMREAD_COLOR)
    if img is None:
        print("Could not decode PNG input", file=sys.stderr)
        return 1

    engine = RapidOCR(intra_op_num_threads=4, inter_op_num_threads=1)
    results, _ = engine(img)
    if not results:
        return 0

    text = _format_results(results)
    if text:
        sys.stdout.write(text + "\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
