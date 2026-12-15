"""Deterministic motion-sequence QA helpers (metrics are inspection aids, not grades)."""
from __future__ import annotations

import html
import json
import math
import re
from pathlib import Path
from typing import Any

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont, ImageOps

FRAME_COUNT = 480
FPS = 60
LANDMARKS = (0, 120, 240, 360, 479)
FRAME_NAME = re.compile(r"^frame_(\d{3})\.png$")


def _frame_paths(sequence_dir: Path) -> list[Path]:
    paths: dict[int, Path] = {}
    for path in sequence_dir.iterdir():
        if not path.is_file():
            continue
        match = FRAME_NAME.fullmatch(path.name)
        if match:
            paths[int(match.group(1))] = path
    expected = set(range(FRAME_COUNT))
    missing = sorted(expected - paths.keys())
    extra = sorted(paths.keys() - expected)
    if missing or extra:
        raise ValueError(
            f"expected exactly frame_000.png..frame_479.png in {sequence_dir}; "
            f"missing={missing[:12]}{'…' if len(missing) > 12 else ''}, "
            f"unexpected indices={extra[:12]}"
        )
    return [paths[index] for index in range(FRAME_COUNT)]


def _robust_outliers(values: list[float], *, min_delta: float = 1.0) -> tuple[float, float, list[int]]:
    data = np.asarray(values, dtype=np.float64)
    median = float(np.median(data))
    mad = float(np.median(np.abs(data - median)))
    threshold = max(min_delta, 6.0 * 1.4826 * mad)
    indices = [int(i) for i, value in enumerate(data) if abs(float(value) - median) > threshold]
    return median, mad, indices


def _read_timing_data(path: Path | None) -> tuple[list[float] | None, str]:
    if path is None:
        return None, "No per-frame timing data supplied; image file mtimes are not treated as frame timings."
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
        values = data.get("frame_times_ms") if isinstance(data, dict) else data
        if not isinstance(values, list) or len(values) != FRAME_COUNT:
            raise ValueError("expected a JSON array of exactly 480 frame durations in milliseconds")
        result = [float(value) for value in values]
        if any(not math.isfinite(value) or value < 0 for value in result):
            raise ValueError("frame durations must be finite, non-negative milliseconds")
        return result, f"Per-frame durations loaded from {path}."
    except (OSError, json.JSONDecodeError, TypeError, ValueError) as error:
        raise ValueError(f"cannot read --frame-times {path}: {error}") from error


def _load_capture_metadata(path: Path | None) -> dict[str, Any] | None:
    if path is None or not path.exists():
        return None
    try:
        value = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise ValueError(f"cannot read capture metadata {path}: {error}") from error
    if not isinstance(value, dict):
        raise ValueError(f"capture metadata must be a JSON object: {path}")
    return value


def _select_roi(image: Image.Image, fixed_roi: tuple[float, float, float, float] | None) -> tuple[tuple[int, int, int, int], float | None]:
    width, height = image.size
    crop_w, crop_h = max(1, width // 4), max(1, height // 4)
    if fixed_roi is not None:
        x, y, w, h = fixed_roi
        if not (0 <= x < 1 and 0 <= y < 1 and 0 < w <= 1 and 0 < h <= 1 and x + w <= 1 and y + h <= 1):
            raise ValueError("--roi normalized x,y,w,h must lie within [0,1]")
        left, top = round(x * width), round(y * height)
        right, bottom = round((x + w) * width), round((y + h) * height)
        return (left, top, max(left + 1, right), max(top + 1, bottom)), None

    # Content-agnostic heuristic: locate a high local edge-energy crop. It can
    # select texture/noise rather than a meaningful fine line; inspect manually.
    gray = image.convert("L")
    edges = np.asarray(gray.filter(ImageFilter.FIND_EDGES), dtype=np.float32)
    step_x, step_y = max(1, crop_w // 2), max(1, crop_h // 2)
    best_box = (0, 0, crop_w, crop_h)
    best_score = -1.0
    for top in range(0, max(1, height - crop_h + 1), step_y):
        for left in range(0, max(1, width - crop_w + 1), step_x):
            patch = edges[top : top + crop_h, left : left + crop_w]
            score = float(np.mean(patch))
            if score > best_score:
                best_score = score
                best_box = (left, top, left + crop_w, top + crop_h)
    return best_box, best_score


def _make_contact_sheet(sequence_dir: Path, output: Path, indices: list[int], sizes: dict[str, Any]) -> None:
    columns, thumb_w, label_h, margin = 4, 360, 28, 12
    source_w, source_h = int(sizes["width"]), int(sizes["height"])
    thumb_h = max(1, round(thumb_w * source_h / source_w))
    rows = math.ceil(len(indices) / columns)
    sheet = Image.new("RGB", (margin + columns * (thumb_w + margin), margin + rows * (thumb_h + label_h + margin)), (24, 27, 32))
    draw = ImageDraw.Draw(sheet)
    font = ImageFont.load_default()
    for order, index in enumerate(indices):
        with Image.open(sequence_dir / f"frame_{index:03d}.png") as source:
            frame = source.convert("RGB")
            thumb = ImageOps.fit(frame, (thumb_w, thumb_h), method=Image.Resampling.LANCZOS)
        x = margin + (order % columns) * (thumb_w + margin)
        y = margin + (order // columns) * (thumb_h + label_h + margin)
        sheet.paste(thumb, (x, y))
        draw.text((x + 2, y + thumb_h + 4), f"frame {index:03d}  t={index / FPS:.3f}s", fill=(235, 238, 242), font=font)
    sheet.save(output, format="PNG", optimize=True)


def _make_closeup_sheet(sequence_dir: Path, output: Path, indices: list[int], fixed_roi: tuple[float, float, float, float] | None) -> list[dict[str, Any]]:
    columns, cell_w, label_h, margin = 3, 640, 34, 12
    crop_w, crop_h = 640, 360
    rows = math.ceil(len(indices) / columns)
    sheet = Image.new("RGB", (margin + columns * (cell_w + margin), margin + rows * (crop_h + label_h + margin)), (24, 27, 32))
    draw = ImageDraw.Draw(sheet)
    font = ImageFont.load_default()
    records: list[dict[str, Any]] = []
    for order, index in enumerate(indices):
        with Image.open(sequence_dir / f"frame_{index:03d}.png") as source:
            frame = source.convert("RGB")
            box, edge_score = _select_roi(frame, fixed_roi)
            crop = frame.crop(box).resize((crop_w, crop_h), Image.Resampling.NEAREST)
            original_size = frame.size
        x = margin + (order % columns) * (cell_w + margin)
        y = margin + (order // columns) * (crop_h + label_h + margin)
        sheet.paste(crop, (x, y))
        label = f"frame {index:03d}  crop={box[0]},{box[1]}:{box[2]},{box[3]}"
        draw.text((x + 2, y + crop_h + 4), label, fill=(235, 238, 242), font=font)
        records.append({
            "frame": index,
            "crop_pixels_xyxy": list(box),
            "crop_normalized_xywh": [box[0] / original_size[0], box[1] / original_size[1],
                                     (box[2] - box[0]) / original_size[0], (box[3] - box[1]) / original_size[1]],
            "edge_energy_heuristic": edge_score,
            "selection": "user ROI" if fixed_roi is not None else "highest local FIND_EDGES mean in a quarter-frame crop",
        })
    sheet.save(output, format="PNG", optimize=True)
    return records


def review_sequence(
    sequence_dir: Path,
    output_dir: Path,
    *,
    stage: str,
    every: int = 30,
    frame_times_path: Path | None = None,
    capture_metadata_path: Path | None = None,
    roi: tuple[float, float, float, float] | None = None,
) -> dict[str, Any]:
    if every < 1:
        raise ValueError("contact-sheet interval must be at least one frame")
    paths = _frame_paths(sequence_dir)
    output_dir.mkdir(parents=True, exist_ok=True)
    output_names = ("contact-sheet.png", "fine-line-closeups.png", "motion-review.json", "index.html")
    collisions = [name for name in output_names if (output_dir / name).exists()]
    if collisions:
        raise FileExistsError(f"refusing to overwrite existing review outputs: {', '.join(collisions)}")

    width = height = None
    previous: np.ndarray | None = None
    differences: list[dict[str, Any]] = []
    modes: set[str] = set()
    for index, path in enumerate(paths):
        try:
            with Image.open(path) as source:
                source.load()
                if width is None:
                    width, height = source.size
                elif source.size != (width, height):
                    raise ValueError(f"frame {index} is {source.size}, expected {(width, height)}")
                modes.add(source.mode)
                current = np.asarray(source.convert("RGB"), dtype=np.uint8)
        except (OSError, ValueError) as error:
            raise ValueError(f"invalid PNG frame {index} ({path}): {error}") from error
        if previous is not None:
            delta = np.abs(current.astype(np.int16) - previous.astype(np.int16))
            pixel_delta = np.max(delta, axis=2)
            differences.append({
                "from_frame": index - 1,
                "to_frame": index,
                "mean_abs_rgb": float(np.mean(delta, dtype=np.float64)),
                "p95_abs_rgb": float(np.percentile(delta, 95)),
                "changed_pixel_fraction_gt4": float(np.mean(pixel_delta > 4)),
                "changed_pixel_fraction_gt16": float(np.mean(pixel_delta > 16)),
            })
        previous = current

    assert width is not None and height is not None
    motion_values = [record["mean_abs_rgb"] for record in differences]
    motion_median, motion_mad, motion_outlier_indices = _robust_outliers(motion_values)
    motion_by_index = sorted(range(len(differences)), key=lambda idx: differences[idx]["mean_abs_rgb"], reverse=True)
    top_motion = motion_by_index[: min(12, len(motion_by_index))]
    timing_values, timing_note = _read_timing_data(frame_times_path)
    timing_outliers: list[int] = []
    timing_statistics: dict[str, float] | None = None
    if timing_values is not None:
        timing_median, timing_mad, timing_outliers = _robust_outliers(timing_values, min_delta=0.01)
        timing_statistics = {
            "median_ms": timing_median,
            "mad_ms": timing_mad,
            "p95_ms": float(np.percentile(timing_values, 95)),
            "max_ms": max(timing_values),
        }

    sheet_indices = sorted(set(range(0, FRAME_COUNT, every)) | set(LANDMARKS))
    _make_contact_sheet(sequence_dir, output_dir / "contact-sheet.png", sheet_indices,
                        {"width": width, "height": height})
    candidate_frames = set(LANDMARKS)
    candidate_frames.update(index + 1 for index in top_motion)
    candidate_frames.update(index + 1 for index in motion_outlier_indices)
    if timing_outliers:
        candidate_frames.update(timing_outliers)
    # Keep the enlarged crop sheet compact even if a noisy sequence produces
    # many statistical outliers. Prioritize fixed landmarks and worst timings,
    # then the strongest difference candidates.
    prioritized = list(LANDMARKS)
    if timing_values is not None:
        prioritized.extend(sorted(timing_outliers, key=lambda index: timing_values[index], reverse=True))
    prioritized.extend(index + 1 for index in sorted(
        motion_outlier_indices,
        key=lambda idx: abs(differences[idx]["mean_abs_rgb"] - motion_median),
        reverse=True,
    ))
    prioritized.extend(index + 1 for index in top_motion)
    selected_closeups = list(dict.fromkeys(prioritized))[:24]
    closeup_indices = sorted(selected_closeups)
    closeups = _make_closeup_sheet(sequence_dir, output_dir / "fine-line-closeups.png", closeup_indices, roi)
    motion_outliers = [{
        **differences[index],
        "robust_deviation": (differences[index]["mean_abs_rgb"] - motion_median) / (1.4826 * motion_mad)
            if motion_mad > 0 else None,
        "selection_reason": "robust temporal-difference outlier; inspect, not a defect verdict",
    } for index in motion_outlier_indices]
    timing_outlier_records = [{
        "frame": index,
        "frame_time_ms": timing_values[index] if timing_values is not None else None,
        "selection_reason": "robust per-frame duration outlier; correlate with logs and workload",
    } for index in timing_outliers]

    capture_metadata = _load_capture_metadata(capture_metadata_path)
    report: dict[str, Any] = {
        "schema": "wyrm.motion-review.v1",
        "stage": stage,
        "sequence": {
            "directory": str(sequence_dir),
            "frame_count": FRAME_COUNT,
            "fps": FPS,
            "duration_seconds": FRAME_COUNT / FPS,
            "sample_time_rule": "frame_index / 60 seconds (frames 0..479; final sample at 7.983333s)",
            "size": {"width": width, "height": height},
            "png_modes": sorted(modes),
        },
        "camera": capture_metadata.get("camera") if capture_metadata else {
            "id": "path",
            "metadata_status": "not recorded; see capture command contract",
        },
        "device": capture_metadata.get("device") if capture_metadata else {
            "metadata_status": "not recorded; no device metadata was supplied",
        },
        "capture_metadata_file": str(capture_metadata_path) if capture_metadata_path else None,
        "frame_difference": {
            "metric": "mean absolute difference over RGB samples, 0..255, adjacent frame pairs",
            "median": motion_median,
            "mad": motion_mad,
            "robust_outlier_threshold_rule": "abs(value - median) > max(1.0, 6 * 1.4826 * MAD)",
            "outliers": motion_outliers,
            "largest_differences_for_inspection": [differences[index] for index in top_motion],
            "all_adjacent_pairs": differences,
        },
        "frame_timing": {
            "source": str(frame_times_path) if frame_times_path else None,
            "status": timing_note,
            "statistics": timing_statistics,
            "outliers": timing_outlier_records,
        },
        "inspection_candidates": {
            "frames": sorted(candidate_frames),
            "closeup_frames": closeup_indices,
            "reasons": [
                "required landmark frames 0, 120, 240, 360 and 479",
                "largest adjacent-frame pixel changes and robust difference outliers (expected camera movement can be large)",
                "per-frame duration outliers when timing data is supplied",
            ],
            "fine_line_crop_selection": "edge-density heuristic only; may prioritize textures, borders, or noise",
        },
        "artifacts": {
            "contact_sheet": "contact-sheet.png",
            "fine_line_closeups": "fine-line-closeups.png",
            "report": "motion-review.json",
        },
        "limitations": [
            "No automatic aesthetic or pass/fail grade is produced.",
            "Large frame differences can be expected camera motion; outliers are review candidates, not detected defects.",
            "Global pixel differences do not reliably isolate fine-line shimmer, shadow popping, halo leakage, or subpixel motion.",
            "The edge-density crop is content-agnostic; manually inspect it and use --roi for a stable region of interest.",
            "Frame times are unavailable unless supplied as 480 measured values in milliseconds; image file mtimes are not timing telemetry.",
            "An offline sequence cannot replace continuous playback inspection on the target display/device.",
        ],
    }
    (output_dir / "motion-review.json").write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    _write_html_report(output_dir, report)
    return report


def _write_html_report(output_dir: Path, report: dict[str, Any]) -> None:
    stage = html.escape(str(report["stage"]))
    sequence = report["sequence"]
    differences = report["frame_difference"]
    top = differences["largest_differences_for_inspection"]
    outliers = differences["outliers"]
    timing = report["frame_timing"]
    limitation_items = "".join(f"<li>{html.escape(item)}</li>" for item in report["limitations"])
    candidates = ", ".join(map(str, report["inspection_candidates"]["frames"]))
    camera_device_json = html.escape(json.dumps(
        {"camera": report.get("camera"), "device": report.get("device")}, indent=2, ensure_ascii=False,
    ))
    top_rows = "".join(
        f"<tr><td>{row['from_frame']} → {row['to_frame']}</td><td>{row['mean_abs_rgb']:.4f}</td>"
        f"<td>{row['p95_abs_rgb']:.2f}</td><td>{row['changed_pixel_fraction_gt4']:.3%}</td></tr>"
        for row in top
    ) or "<tr><td colspan='4'>No adjacent frame pairs</td></tr>"
    outlier_rows = "".join(
        f"<li>{row['from_frame']} → {row['to_frame']}: mean RGB delta {row['mean_abs_rgb']:.4f}</li>"
        for row in outliers
    ) or "<li>No robust difference outliers identified.</li>"
    timing_summary = html.escape(str(timing["status"]))
    metadata = report.get("capture_metadata_file") or "not supplied"
    document = f"""<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Wyrm motion QA — {stage}</title>
<style>body{{font:16px system-ui,sans-serif;max-width:1200px;margin:2rem auto;padding:0 1rem;color:#20242a}}img{{max-width:100%;height:auto;background:#181b20}}table{{border-collapse:collapse}}td,th{{border:1px solid #bbb;padding:.4rem .7rem;text-align:left}}.note{{background:#fff5d6;padding:.8rem}}</style>
<h1>Motion QA — stage {stage}</h1>
<p>{sequence['frame_count']} frames at {sequence['fps']} Hz; {sequence['size']['width']}×{sequence['size']['height']}; capture metadata: {html.escape(str(metadata))}</p>
<h2>Camera and device metadata</h2><pre>{camera_device_json}</pre>
<div class="note"><strong>Inspection support only:</strong> this report does not assign an aesthetic or pass/fail grade. Frame-difference peaks may be normal camera motion.</div>
<h2>Contact sheet</h2><p>Selected at the configured frame interval plus required landmarks.</p><img src="contact-sheet.png" alt="Motion contact sheet">
<h2>Fine-line closeup candidates</h2><p>Content-agnostic edge-energy crops, enlarged with nearest-neighbour sampling. These may select texture/noise; inspect manually.</p><img src="fine-line-closeups.png" alt="Fine line candidate closeups">
<h2>Largest frame-to-frame changes</h2><table><thead><tr><th>Transition</th><th>Mean |ΔRGB|</th><th>P95 |ΔRGB|</th><th>Pixels with Δ&gt;4</th></tr></thead><tbody>{top_rows}</tbody></table>
<h2>Robust difference outlier candidates</h2><ul>{outlier_rows}</ul>
<h2>Frame timing</h2><p>{timing_summary}</p>
<h2>Manual review candidates</h2><p>Frame indices: {html.escape(candidates)}</p>
<h2>Limits</h2><ul>{limitation_items}</ul>
<p>Machine-readable details: <a href="motion-review.json">motion-review.json</a>.</p></html>
"""
    (output_dir / "index.html").write_text(document, encoding="utf-8")
