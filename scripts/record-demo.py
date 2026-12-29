"""Encode the three sample panels instead of recording the user's desktop."""
import subprocess
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "build/video-tools"))
import imageio_ffmpeg

video = root / "docs/media/peek-ghost-demo.mp4"
ffmpeg = imageio_ffmpeg.get_ffmpeg_exe()
subprocess.run([ffmpeg, "-v", "error", "-y", "-ignore_loop", "1",
                "-i", str(root / "docs/images/peek-demo-hd.gif"),
                "-vf", "setpts=2*PTS,fps=10,tpad=stop_mode=clone:stop_duration=4",
                "-t", "10.6", "-c:v", "libx264", "-crf", "14",
                "-pix_fmt", "yuv420p", "-movflags", "+faststart", str(video)], check=True)
subprocess.run([ffmpeg, "-v", "error", "-xerror", "-i", str(video),
                "-f", "null", "-"], check=True)
