import pathlib, sys, shutil
src=pathlib.Path(sys.argv[1]).resolve()
dst=pathlib.Path(sys.argv[2]).resolve()
dst.mkdir(parents=True,exist_ok=True)
names="Axel Harper Justus Lina Maelle Malo Noe Quinn Sebastien Siwis Skye Solara Tom Tristan Zoe".split()
pitch=[-1,-1,-3,6,5,-2,-5,5,-6,5,7,4,0,-4,6]
for i,name in enumerate(names):
 shutil.copyfile(src/f"vocoder-{i}.weights",dst/f"{name}.weights")
 (dst/f"{name}.rc").write_text(f'101 RCDATA "{name}.weights"\n102 RCDATA "{name}.meta"\n')
 (dst/f"{name}.meta").write_text(f"{name}\n{pitch[i]}\n")
(dst/'build.bat').write_text('@echo off\ncd /d "%~dp0"\n'+''.join(f'rc /nologo {n}.rc && link /nologo /dll /noentry /machine:x64 /out:{n}.dll {n}.res || exit /b 1\n' for n in names))
