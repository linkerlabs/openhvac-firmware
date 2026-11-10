"""OpenHVAC Automated Unit Test Suite."""
import sys
from pathlib import Path

_REPO_ROOT = Path(__file__).resolve().parent.parent
_PROD_DIR = _REPO_ROOT / "production"
if _PROD_DIR.exists() and str(_PROD_DIR) not in sys.path:
    sys.path.insert(0, str(_PROD_DIR))
