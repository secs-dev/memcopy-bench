import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, "tools"))

project = "Memcopy Bench"
master_doc = "index"
html_theme = "alabaster"
exclude_patterns = ["_build", "doxygen_out"]

extensions = [
    "sphinx.ext.autodoc",
    "sphinx.ext.napoleon",
    "breathe",
    "exhale",
]

breathe_projects = {"Memcopy Bench": os.path.join(HERE, "doxygen_out", "xml")}
breathe_default_project = "Memcopy Bench"

exhale_args = {
    "containmentFolder": os.path.join(HERE, "api", "cpp"),
    "rootFileName": "library_root.rst",
    "doxygenStripFromPath": ROOT,
    "createTreeView": True,
}