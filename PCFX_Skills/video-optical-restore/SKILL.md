---
name: video-optical-restore
description: Losslessly trim video clips with ffmpeg stream copy, verify exact frame MD5 & PCM slice equivalence, and propagate a restored reference frame across moving video sequences using BT.709 DIS dense optical flow, occlusion/error masking, temporal mask decay, cool-water edge suppression, and outline-preserving halftone smoothing.
---

# Video Lossless Trimming & Optical-Flow Restoration

Use this skill when trimming video clips without re-encoding or propagating a hand-restored keyframe (`ref.png`) onto subsequent frames of a moving video clip while preserving moving ink outlines, BT.709 color accuracy, and cleaning halftone/dot-screen noise.

## Tool

`tools/drawing/video_restore.py` (`trim`, `verify`, `propagate`).

## Workflow: Lossless Trim & Strict Verification

1. **Trim losslessly with stream copy:**
   ```bash
   python3 tools/drawing/video_restore.py trim input.mp4 trimmed.mp4 --start 0.25 --end 8.0
   ```
   Uses `ffmpeg -c copy -avoid_negative_ts make_zero -movflags +faststart`.

2. **Never trust duration alone — verify exact frame MD5 & audio PCM slice equivalence:**
   ```bash
   python3 tools/drawing/video_restore.py verify input.mp4 trimmed.mp4 --start-frame 3 --check-audio
   ```
   Checks that every decoded video frame's MD5 matches `source[start_frame : start_frame + N]` and locates the decoded `f32le` PCM probe slice in the original audio track.

## Workflow: Optical-Flow Reference Propagation

1. **Extract the first clean frame and restore it** (using `svg-patch-inpaint`, `procedural-atmosphere`, etc.) as `ref.png`.
2. **Preview key frames fast before encoding the whole clip:**
   ```bash
   python3 tools/drawing/video_restore.py propagate trimmed.mp4 ref.png restored.mp4 \
     --size 1280x800 --preview-frames 0,40,144,216 --preview-dir /tmp
   ```
   Open `/tmp/preview_*.png` with `Read` (when vision/`--mmproj` is enabled) to check for warping artifacts, occlusion flicker, color cast, or edge halos.
3. **Encode the full video (BT.709 matrix-locked, H.264 CRF 12, audio copied verbatim):**
   ```bash
   python3 tools/drawing/video_restore.py propagate trimmed.mp4 ref.png restored.mp4 \
     --size 1280x800 --crf 12
   ```
   Pass `--no-color-balance` if you want to skip the cool-water false-edge suppression and subtle cool/warm cast balance.

## How It Works
- Decodes with `-vf scale=in_color_matrix=bt709` and encodes with `-vf scale=out_color_matrix=bt709 -color_trc iec61966-2-1` so BT.709/PC-FX colors do not drift via BT.601 fallback.
- Computes dense optical flow (`cv2.DISOpticalFlow_create`, finest scale `0`) from each frame to the reference frame.
- Warps `ref.png` to the current frame; builds an error/occlusion mask from photometric residual (`delta`, `11x11` local error) and large flow magnitude (`> 35 px`).
- Dilates (`17×17`) and temporally decays the occlusion mask (`0.84` factor) so newly uncovered areas never flicker.
- Smooths flat halftone/dot-screen areas in the fallback frame while boosting fine ink edges (suppressing false edges in cool blue water `B > R + 8` and gently balancing cool/warm casts), then alpha-blends `ref` and fallback.
- Encodes BT.709 `yuv420p` H.264 (`libx264`, configurable `--crf`), copying audio verbatim.

## Pitfalls
- For lossless trims, ffmpeg can only cut on keyframes; always run `verify` and inspect the start/end frames visually if sub-second accuracy is critical.
- Large camera cuts or heavy occlusions trigger the fallback branch automatically; split the video at scene cuts and provide a fresh `ref.png` per shot.
- Always preview 3–4 spread-out frames with `--preview-frames` before running a long full encode.
