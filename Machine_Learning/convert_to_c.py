from pathlib import Path
import argparse
import hashlib
import hmac
import io
import warnings
import joblib
from micromlgen import port
from sklearn.exceptions import InconsistentVersionWarning
from sklearn.tree import DecisionTreeClassifier
from training import FEATURES, CLASSES

BASE_DIR = Path(__file__).resolve().parent
REPO_ROOT = BASE_DIR.parent

model_path = BASE_DIR / "tinyml_model.pkl"

# Verify trusted bytes before unpickling: type checks cannot prevent code execution.
parser = argparse.ArgumentParser(description="Export a trusted Decision Tree to C")
parser.add_argument("--model-sha256", default="effa5b81473fd5131dd319c9206bbeee252daabfaaa28db17b45362043993d93",
                    help="SHA-256 from a trusted training run; never trust a digest supplied with an unknown pickle")
args = parser.parse_args()
payload = model_path.read_bytes()
if not hmac.compare_digest(hashlib.sha256(payload).hexdigest(), args.model_sha256.lower()):
    raise ValueError("Model integrity check failed; use --model-sha256 only for a model from your own trusted training run")

with warnings.catch_warnings():
    warnings.simplefilter("error", InconsistentVersionWarning)
    model = joblib.load(io.BytesIO(payload))
if not isinstance(model, DecisionTreeClassifier):
    raise ValueError("The ESP32 exporter expects the saved DecisionTreeClassifier")
if list(model.feature_names_in_) != FEATURES or list(model.classes_) != CLASSES:
    raise ValueError("Model feature order or class IDs differ from the firmware contract")

c_code = port(model)
synthetic = getattr(model, "training_metadata_", {}).get("synthetic_augmentation", {})
if synthetic.get("enabled", False):
    print("Exporting an experimental synthetic-augmented model; it is not independently validated.")
    c_code = "// EXPERIMENTAL: synthetic thermal priors; not independent motor validation.\n" + c_code

target_paths = [
    BASE_DIR / "motor_model.h",
    REPO_ROOT / "Firmware" / "motor_model.h",
    REPO_ROOT / "Firmware_old" / "motor_model.h",
]

for p in target_paths:
    p.parent.mkdir(parents=True, exist_ok=True)
    with open(p, "w", encoding="utf-8") as f:
        f.write(c_code)

print(f"Model converted to C successfully! Exported to {len(target_paths)} locations.")
