"""Generate the exact notices corresponding to sources used in this build."""
from pathlib import Path
import sys

packages = {
    "Dear ImGui": "imgui/LICENSE.txt", "GLFW": "glfw/LICENSE.md",
    "pugixml": "pugixml/LICENSE.md", "dr_libs": "dr_libs/LICENSE",
    "CLAP": "clap/LICENSE", "Signalsmith Stretch": "signalsmith-stretch/LICENSE.txt",
    "Signalsmith Linear": "signalsmith-linear/LICENSE.txt",
    "Steinberg VST 3 SDK": "vst3sdk/LICENSE.txt",
    "Steinberg Base": "vst3sdk/base/LICENSE.txt",
    "Steinberg Plug-in Interfaces": "vst3sdk/pluginterfaces/LICENSE.txt",
    "Steinberg Public SDK": "vst3sdk/public.sdk/LICENSE.txt",
}
third_party = Path(__file__).resolve().parents[2]/"third_party"

def notices(addon=False):
    return "\n\n".join(name + "\n" + "=" * len(name) + "\n\n" + (third_party/file).read_text().strip()
                       for name, file in packages.items() if not addon or file.startswith("vst3sdk/")) + "\n"

if __name__ == "__main__":
    Path(sys.argv[1]).write_text(notices("--addon" in sys.argv))
