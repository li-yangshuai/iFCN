"""Shared circuit workflow, logic validation, and sequential import tools."""
import os
from pathlib import Path

LAYOUT_ROOT = Path(__file__).resolve().parents[2]
REPOSITORY_ROOT = LAYOUT_ROOT.parents[1]
MODEL_ADAPTER = LAYOUT_ROOT / "ifcn_multi_agent_model.mjs"
DEFAULT_GRAPH_DRAW_ATTEMPTS = 200


def build_directory(legacy="build-release"):
    """Use the main build tree, allowing custom and older build locations."""
    if os.environ.get("IFCN_BUILD_DIR"):
        return Path(os.environ["IFCN_BUILD_DIR"]).resolve()
    build = REPOSITORY_ROOT / "build"
    previous = REPOSITORY_ROOT / legacy
    return previous if not build.is_dir() and previous.is_dir() else build
