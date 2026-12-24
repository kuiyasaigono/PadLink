from pathlib import Path
import re
src=Path("../../Plugin/src/main.cpp").read_text()
src=re.sub(r'^#include (?:<[^>]*>|"netpad.h")\n','',src,flags=re.M)
Path("worker.inc").write_text(src)
