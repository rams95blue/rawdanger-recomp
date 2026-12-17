# The AI dub's environment: one folder (dub\), nothing installed system-wide but uv.
#   dub\.venv     Python 3.12 with PyTorch (CUDA), Qwen3-TTS, the speaker encoder
#   dub\models    the model weights (about 5 GB, downloaded once from Hugging Face)
# Run SETUP.bat (or this script). Again later: it checks and repairs, it does not start over.
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$venv = Join-Path $here ".venv"
$py = Join-Path $venv "Scripts\python.exe"
$env:HF_HOME = Join-Path $here "models"
# uv keeps its download cache on C:; dub\ is often on another drive, where it cannot hardlink and warns each time: copy quietly
$env:UV_LINK_MODE = "copy"

function Step($text) { Write-Host ""; Write-Host "== $text" -ForegroundColor Cyan }

Step "uv (a small Python manager that brings its own Python; installed for this user only)"
if (-not (Get-Command uv -ErrorAction SilentlyContinue)) {
    Invoke-RestMethod https://astral.sh/uv/install.ps1 | Invoke-Expression
    $env:Path = (Join-Path $env:USERPROFILE ".local\bin") + ";" + $env:Path
}
uv --version

Step "Python 3.12 in dub\.venv"
if (-not (Test-Path $py)) { uv venv --python 3.12 $venv }
& $py --version

Step "Qwen3-TTS, the speaker encoder and the rest"
uv pip install --python $py qwen-tts soundfile numpy speechbrain scikit-learn huggingface_hub
if ($LASTEXITCODE) { throw "the packages could not be installed" }

Step "PyTorch for the graphics card (CUDA)"
# qwen-tts pulls the PyTorch of PyPI, which on Windows runs on the processor only: the same version again, built for CUDA
$tv = & $py -c "import torch; print(torch.__version__.split('+')[0])"
$av = & $py -c "import torchaudio; print(torchaudio.__version__.split('+')[0])"
$cuda = & $py -c "import torch; print(int(torch.cuda.is_available()))"
if ($cuda -ne "1") {
    $done = $false
    foreach ($index in @("cu128", "cu126", "cu124")) {
        Write-Host "trying torch $tv / torchaudio $av for $index"
        uv pip install --python $py --reinstall "torch==$tv" "torchaudio==$av" --index-url "https://download.pytorch.org/whl/$index"
        if (-not $LASTEXITCODE) { $done = $true; break }
    }
    if (-not $done) {
        Write-Host "no CUDA build of torch ${tv}: the newest CUDA build instead (qwen-tts may warn about the version)" -ForegroundColor Yellow
        uv pip install --python $py --reinstall torch torchaudio --index-url "https://download.pytorch.org/whl/cu128"
    }
}
& $py -c "import torch; ok = torch.cuda.is_available(); print('CUDA:', ok, torch.cuda.get_device_name(0) if ok else '(no NVIDIA card found: the dub will run on the processor, very slowly)')"

Step "the models (once; about 5 GB into dub\models)"
& $py -c @"
from huggingface_hub import snapshot_download
for repo in ('Qwen/Qwen3-TTS-12Hz-1.7B-Base', 'Qwen/Qwen3-TTS-12Hz-0.6B-Base', 'speechbrain/spkrec-ecapa-voxceleb'):
    print('  ', repo, '->', snapshot_download(repo))
"@
if ($LASTEXITCODE) { throw "the models could not be downloaded" }

Step "ready"
Write-Host "Next: DUB.bat (or: dub\.venv\Scripts\python dub\dub.py all). dub\README.md says what each step does."
