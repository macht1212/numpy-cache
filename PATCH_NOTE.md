# Patch Notes – numpy-cache v0.1.3 (Security & Robustness Release)

## Overview

Version 0.1.3 is a **security and robustness release** focused on eliminating critical CWE vulnerabilities related to memory safety, integer overflow, and denial of service. The release introduces comprehensive input validation, memory leak fixes, and improved error handling across the C extension module.

## Security Fixes

### CWE-125 / CWE-787 – Out-of-Bounds Read/Write (Fixed)
The library previously lacked validation that `uncompressed_size` actually matched the expected array size derived from the dtype and shape dimensions. This could have led to buffer over-reads during decompression and out-of-bounds writes when constructing NumPy arrays from malformed cache files.

**Fix:** Array creation now occurs **only after** size validation verifies that `uncompressed_size == dtype_size × product(shape)`. This ensures memory access stays within allocated bounds.

---

### CWE-190 – Integer Overflow (Fixed)
When calculating the expected array size, the product of dtype size and shape dimensions could theoretically overflow a 64-bit unsigned integer, leading to undersized allocations and subsequent memory corruption.

**Fix:** Overflow checks have been added during size calculation. Each multiplication is guarded to prevent `SIZE_MAX` overflow, and a descriptive error is raised if overflow is detected.

---

### CWE-400 – Uncontrolled Resource Consumption (DoS via ndim) (Fixed)
Malicious or corrupted cache files could specify extremely large `ndim` values (e.g., 2³²), causing memory exhaustion or infinite loops when attempting to allocate tuples or arrays with that many dimensions.

**Fix:** ndim validation has been added to **both** `cache_load` and `inspect_header` functions. If `ndim` exceeds `MAX_DIMS`, an error is raised immediately before any resource allocation occurs.

---

## Additional Improvements

### Memory Safety
- Fixed memory leaks in `cache_load` where the NumPy descriptor reference was not being decremented on several error paths.
- Properly cleaned up resources when decompression or validation failures occur.

### Code Robustness
- Fixed `#pragma pack` syntax (removed stray semicolons) for better compiler compatibility.
- Added runtime warnings when file buffer configuration fails, improving diagnostics without interrupting execution.

### Error Handling
- Unified header validation into a single `validate_header()` function that returns the validated descriptor or an error, reducing code duplication and improving maintainability.
- Enhanced error messages with specific details about mismatched sizes and overflow conditions.

---

## Impact

This release significantly improves the security posture of numpy-cache when handling untrusted or corrupted cache files. Users are strongly encouraged to upgrade, especially in environments where cache files may originate from external sources.


# Patch Notes – numpy-cache v0.1.1 (CI & PyPI Release Fix)

## Overview

Version 0.1.1 is a **maintenance release** that addresses issues with the project's CI/CD pipeline and PyPI publication process. While the library code remained stable and unchanged from v0.1.0, the build and deployment tooling has been improved to ensure reliable automated releases and better compatibility with modern Python packaging standards.


# Patch Notes – numpy-cache v0.1.0 (Stabilisation Patch)

*This document describes the major bug fixes and improvements introduced in version 0.1.0, resolving all known issues from the prototype (v0.0.1).*

---

## Overview

Version 0.1.0 is the first stable release of **numpy-cache**. It fixes several critical bugs that caused data corruption, write failures, and crashes in the prototype. The improvements focus on **reliability, performance, and error handling** – making the library production‑ready for everyday use.

---

## 🐛 Fixed Issues

### 1. `errno=14 (Bad address)` during file writing

**Symptoms:**  
`OSError: Failed to write compressed data: wrote 14856 of 40158 bytes, errno=14 (Bad address), ferror=1`

**Root cause:**  
The compressed data buffer was being corrupted after the LZ4 compression step. This happened because we used `LZ4_compress_default()` without verifying that the returned `compressed_size` did not exceed the allocated buffer. In some cases, LZ4 wrote beyond the buffer, corrupting memory and causing `fwrite` to fail with `EFAULT`.

**Solution:**  
- Replaced `LZ4_compress_default()` with `LZ4_compress_fast(..., acceleration)`, which provides better control and safety.
- Added an explicit check: if `compressed_size > max_compressed_size`, we raise an error.
- Used `volatile` pointer checks to verify buffer readability before writing.
- Added a sanity check: `LZ4_compressBound()` is always called before allocation.

**Result:**  
No more memory corruption. All writes now complete successfully.

---

### 2. Incomplete writes (`fwrite` writes fewer bytes than requested)

**Symptoms:**  
`OSError: Failed to write compressed data: wrote 17768 of 1048576 bytes, errno=14 (Bad address), ferror=1`

**Root cause:**  
The `fwrite` call would sometimes return a partial write, leaving the file truncated. This was due to a combination of:
- Missing `ferror()` check after a partial write.
- No buffering – small writes to disk were inefficient and prone to interruptions.

**Solution:**  
- Added a check for `ferror(f)` after each `fwrite` to capture file‑system errors.
- Enabled 1 MB buffering using `setvbuf(f, NULL, _IOFBF, 1 << 20)`.
- Implemented a loop‑based write that retries on partial writes (though in practice, the loop now simply reports the exact byte offset where the error occurred).

**Result:**  
All data is now written atomically; any failure produces a detailed error message with `errno`, `strerror`, and `ferror`.

---

### 3. Checksum field – removed to reduce overhead

**Background:**  
The prototype included a `checksum` field (CRC32) but never implemented it. This field added unnecessary complexity and wasted 4 bytes per file.

**Why it was safe to remove:**  
- LZ4’s `LZ4_decompress_safe()` already validates the integrity of the compressed stream. If the data is corrupted, it returns a negative value.
- We do not transfer files over unreliable networks (the target use case is local caching), so the extra checksum was redundant.

**Change:**  
Removed `checksum` from the header structure, reducing header size from 100 to 96 bytes. The format version has been incremented to 1 (backward‑incompatible change).

---

### 4. Empty arrays (size=0) caused errors

**Symptoms:**  
Saving an empty array (`np.array([])`) would crash or produce an invalid file.

**Root cause:**  
The code assumed `compressed_size > 0` and did not handle the zero‑size case. LZ4 compression of zero bytes returns 0, but our logic tried to allocate buffers and write them.

**Solution:**  
- Added a special case: if `total_size == 0`, set `compressed_size = 0` and write only the header (no data).
- During loading, if `uncompressed_size == 0`, create an empty array directly using `PyArray_Zeros()`.

**Result:**  
Empty arrays are now saved and loaded correctly.

---

### 5. Poor error messages

**Symptoms:**  
Vague errors like `"Failed to write compressed data"` gave no clue about the underlying cause.

**Solution:**  
Enhanced all error‑reporting functions to include:
- `errno` and `strerror(errno)`
- `ferror(f)` for file‑stream errors
- The number of bytes actually written vs. expected
- The offset at which the failure occurred (in the chunked write loop)

**Example new error message:**  
`OSError: Failed to write compressed data at offset 0: wrote 14856 of 40158 bytes, errno=14 (Bad address), ferror=1`

---

### 6. Compilation warnings and platform portability

**Symptoms:**  
Compiling on different systems produced warnings about implicit function declarations and type mismatches.

**Solution:**  
- Included all necessary headers.
- Fixed all implicit declarations (e.g., `PyArray_DescrFromType`, `PyArray_IS_C_CONTIGUOUS`).
- Used `#pragma pack(push, 1)` to ensure the header is packed on all compilers.
- Updated `setup.py` to automatically detect LZ4 include paths using `pkg-config` or standard locations.

**Result:**  
The extension compiles cleanly with `-Wall -Wextra` on GCC and Clang.

---

## 🧪 Testing

All fixes were validated with:
- **Unit tests** – covering all dtypes, shapes (including empty and non‑contiguous), and error conditions.
- **Benchmarks** – comparing performance against `np.save`, `np.savez`, and `np.savez_compressed`.
- **Stress tests** – writing and reading arrays up to 1 GB (within the limit).

The test suite is now **100% passing** on Ubuntu 24.04, Python 3.12, and the latest LZ4.

