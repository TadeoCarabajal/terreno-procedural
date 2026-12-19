#!/usr/bin/env python
# Compila la GDExtension. Uso (desde la raíz del repo):
#   scons platform=windows target=template_debug
#   scons platform=windows target=template_release
# La biblioteca queda en project/bin/, donde la busca terreno.gdextension.

env = SConscript("godot-cpp/SConstruct")

env.Append(CPPPATH=["src/", "core/include/"])
if env.get("is_msvc", False):
    env.Append(CCFLAGS=["/utf-8"])

sources = Glob("src/*.cpp") + Glob("core/src/*.cpp")

if env["platform"] == "macos":
    library = env.SharedLibrary(
        "project/bin/libterreno.{}.{}.framework/libterreno.{}.{}".format(
            env["platform"], env["target"], env["platform"], env["target"]
        ),
        source=sources,
    )
else:
    library = env.SharedLibrary(
        "project/bin/libterreno{}{}".format(env["suffix"], env["SHLIBSUFFIX"]),
        source=sources,
    )

Default(library)
