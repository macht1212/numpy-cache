import os
import sys

import numpy as np
from setuptools import Extension, setup

LZ4_DIR = os.path.join("csrc", "lz4")

if sys.platform == "win32":
    # MSVC flags. _CRT_SECURE_NO_WARNINGS keeps the standard C file API
    # (fopen, strerror, ...) warning-free on Visual Studio.
    extra_compile_args = ["/O2"]
    define_macros = [("_CRT_SECURE_NO_WARNINGS", "1")]
else:
    extra_compile_args = ["-O3"]
    define_macros = []

cache_module = Extension(
    "numpy_cache._cache",
    sources=[
        os.path.join("csrc", "cache_module.c"),
        os.path.join(LZ4_DIR, "lz4.c"),
    ],
    include_dirs=[np.get_include(), LZ4_DIR],
    define_macros=define_macros,
    extra_compile_args=extra_compile_args,
    depends=[os.path.join(LZ4_DIR, "lz4.h")],
)

print("=== Build configuration ===")
print(f"NumPy include: {np.get_include()}")
print(f"LZ4 source directory: {LZ4_DIR}")
print(f"Compile args: {extra_compile_args}")
print("===========================")

setup(
    name="numpy-cache",
    version="0.1.3",
    packages=["numpy_cache"],
    package_dir={"": "src"},
    ext_modules=[cache_module],
    zip_safe=False,
)
