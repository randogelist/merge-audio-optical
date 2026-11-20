"""Build the C renderer for ctypes. It uses no CPython runtime symbols."""
import os

from setuptools import Extension, setup
from setuptools.command.bdist_wheel import bdist_wheel
from setuptools.command.build_ext import build_ext


class NativeBuild(build_ext):
    def get_ext_filename(self, fullname):
        suffix = ".dll" if os.name == "nt" else ".so"
        return os.path.join(*fullname.split(".")) + suffix

    def get_export_symbols(self, ext):
        return []  # AA_API exports the C interface on Windows.

    def get_libraries(self, ext):
        return ext.libraries

    def build_extensions(self):
        flags = ["/std:c11"] if self.compiler.compiler_type == "msvc" else ["-std=c11"]
        for ext in self.extensions:
            ext.extra_compile_args = flags
        super().build_extensions()


class NativeWheel(bdist_wheel):
    def get_tag(self):
        _, _, platform = super().get_tag()
        return "py3", "none", platform


setup(
    ext_modules=[
        Extension(
            "audio_anchor._native",
            sources=[
                "native/audio_anchor.c",
                "gui/v6/src/sound.c",
                "gui/v6/src/sound_fx.c",
                "gui/v6/src/hadamard.c",
            ],
            include_dirs=["native", "gui/v6/src"],
            depends=[
                "native/audio_anchor.h",
                "gui/v6/src/sound.h",
                "gui/v6/src/sound_fx.h",
                "gui/v6/src/hadamard.h",
            ],
            define_macros=[("AA_BUILD_DLL", "1")],
            libraries=[] if os.name == "nt" else ["m"],
        ),
    ],
    cmdclass={"build_ext": NativeBuild, "bdist_wheel": NativeWheel},
)
