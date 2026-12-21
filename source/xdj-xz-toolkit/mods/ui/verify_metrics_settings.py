"""Compile the actual settings default/parse/format path without host filesystem I/O."""
import argparse
import json
from pathlib import Path
import subprocess

p=argparse.ArgumentParser(description=__doc__);p.add_argument('--zig',type=Path,required=True);p.add_argument('--output',type=Path,required=True);a=p.parse_args()
root=Path(__file__).resolve().parents[1]
out=a.output.resolve();out.mkdir(parents=True,exist_ok=True)
text=(root/'settings.c').read_text();start=text.index('int xz_settings_look(');end=text.index('static int paths(')
source='''#include "settings.h"
#include "ui/themes.h"
#include "ui/wave_viewport.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
'''+text[start:end]+'''
/* metrics_enabled and ram_debug are opt-in preferences (default 0). metrics_enabled keeps its version-1
   wire slot (field 37) and preserves stored 0/1 values while older records without it stay 0. */
int main(void){
 struct xz_settings a,b,c;char text[2048];unsigned present=0;xz_settings_default(&a);assert(a.metrics_enabled==0&&a.ram_debug==0);
 for(int on=0;on<2;on++){a.metrics_enabled=on;a.ram_debug=on;assert(xz_settings_format(&a,text,sizeof(text))>0);assert(strstr(text,on?"metrics_enabled=1\\n":"metrics_enabled=0\\n"));
  assert(!xz_settings_parse(text,&b));assert(b.metrics_enabled==on&&b.ram_debug==on&&!memcmp(&a,&b,sizeof(a)));}
 /* 0.7.x 63-field record (no readouts_opt_in) with forced 1/1 resets both to 0. */
 { char legacy[2048];a.metrics_enabled=1;a.ram_debug=1;assert(xz_settings_format(&a,legacy,sizeof(legacy))>0);
   char *mark=strstr(legacy,"readouts_opt_in=");assert(mark);*mark=0;
   assert(!xz_settings_parse_present(legacy,&b,&present)&&present==63&&b.metrics_enabled==0&&b.ram_debug==0);
   char *m=strstr(legacy,"metrics_enabled=1\\n");assert(m);m[16]='0';
   assert(!xz_settings_parse_present(legacy,&b,&present)&&present==63&&b.metrics_enabled==0&&b.ram_debug==1); }
 a.metrics_enabled=1;assert(xz_settings_format(&a,text,sizeof(text))>0);assert(!xz_settings_parse_present(text,&b,&present)&&present>37);
 xz_settings_default(&c);c.metrics_enabled=1;b.metrics_enabled=0;assert(!xz_settings_overlay(&c,&b,present)&&c.metrics_enabled==0);
 char *field=strstr(text,"metrics_enabled=");assert(field);*field=0;
 assert(!xz_settings_parse(text,&b)&&b.metrics_enabled==0);
 a.metrics_enabled=2;assert(xz_settings_format(&a,text,sizeof(text))<0);
 assert(!xz_settings_parse("XZ_MODS_SETTINGS 1\\nstems=0\\ngate=0\\nsmart=0\\ntheme=0\\nstem_page=0\\nshift_pages=0\\npad_feedback=1\\nshift_keysync=0\\n",&b)&&b.metrics_enabled==0&&b.ram_debug==0);
 puts("PASS metrics opt-in: default OFF, stored 0 and 1 round-trip and overlay, slot preserved, truncated/8-field records read OFF, invalid value 2 refused");return 0;
}
'''
(out/'settings-test.c').write_text(source)
binary=out/'settings-test.exe'
subprocess.run([str(a.zig.resolve()),'cc','-O2','-std=c11','-UNDEBUG','-Wall','-Wextra','-Werror','-I',str(root),str(out/'settings-test.c'),str(root/'ui/beat_jump.c'),'-o',str(binary)],check=True)
subprocess.run([str(binary)],check=True)
schema=json.loads((root/'settings-schema.json').read_text())
# metrics_enabled and ram_debug are active boolean switches (default 0) in their original wire slots.
metrics_field=[f for f in schema['fields'] if f['key']=='metrics_enabled']
assert len(metrics_field)==1 and (metrics_field[0]['default'],metrics_field[0]['readonly'])==(0,False)
assert 'metrics_enabled' not in schema['retired_fields']
wire=schema['wire_order'];assert wire.index('metrics_enabled')==36 and wire[37]=='stem_order'
assert 38 in schema['accepted_field_counts'] and len(wire) in schema['accepted_field_counts']
assert wire[-1]=='readouts_opt_in' and 'readouts_opt_in' in schema['derived_fields']
import sys as _sys;_sys.path.insert(0,str(root.parent));from builder import usb_settings as _us
py_default=_us.serialize(_us.defaults(schema),schema)
assert _us.parse(py_default,schema)['metrics_enabled']==0 and _us.parse(py_default,schema)['ram_debug']==0
c_default=out/'c-defaults.c'
c_default.write_text('#include "settings.h"\n#include "ui/themes.h"\n#include "ui/wave_viewport.h"\n#include <stdio.h>\n#include <string.h>\n'+text[start:end]+'\nint main(int argc,char **argv){struct xz_settings s;char b[1024];xz_settings_default(&s);int n=xz_settings_format(&s,b,sizeof(b));if(n<0||argc!=2)return 1;FILE *f=fopen(argv[1],"wb");if(!f)return 2;fwrite(b,1,(size_t)n,f);return fclose(f)?3:0;}\n')
subprocess.run([str(a.zig.resolve()),'cc','-O2','-std=c11','-I',str(root),str(c_default),str(root/'ui/beat_jump.c'),'-o',str(out/'c-defaults.exe')],check=True)
c_default_bin=out/'c-defaults.cfg'
subprocess.run([str(out/'c-defaults.exe'),str(c_default_bin)],check=True)
assert c_default_bin.read_bytes()==py_default,'Native defaults differ from schema defaults'
stem=[f for f in schema['fields'] if f['key']=='stem_order'][0];assert (stem['default'],stem['max'])==(0,5)
print('PASS schema: metrics_enabled opt-in (default 0) in wire slot 37, stem_order after it, readouts_opt_in marker at field',len(wire),'legacy 38-field and current',len(wire),'field records accepted')
