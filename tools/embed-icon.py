#!/usr/bin/env python3
# Turns brand/restudios-icon.svg into src/icon_svg.h so the binary carries its own logo.
import re, sys
svg = open(sys.argv[1]).read()
svg = re.sub(r'<!--.*?-->', '', svg, flags=re.S)
svg = "\n".join(l.strip() for l in svg.splitlines() if l.strip())
lit = '"' + svg.replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n"\n"') + '\\n"'
open(sys.argv[2], 'w').write("// Generated from brand/restudios-icon.svg by `make icon`. Do not edit.\n"
                             "static const char k_icon_svg[] =\n" + lit + ";\n")
