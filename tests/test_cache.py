import os
import tempfile

import numpy as np
import pytest
from numpy_cache._cache import (
    ACCELERATION_DEFAULT,
    ACCELERATION_MAX,
    ACCELERATION_MIN,
    MAGIC,
    MAX_DIMS,
    MAX_SIZE,
    VERSION,
    inspect,
    load,
    save,
)


@pytest.fixture
def temp_file():
    fd, path = tempfile.mkstemp(suffix=".npc")
    os.close(fd)
    yield path
    if os.path.exists(path):
        os.remove(path)


@pytest.fixture
def sample_array():
    return np.random.randn(100, 100).astype(np.float32)

def test_roundtrip(temp_file, sample_array):
    save(sample_array, temp_file)
    loaded = load(temp_file)
    np.testing.assert_array_equal(sample_array, loaded)


@pytest.mark.parametrize("dtype", [
    np.float32, np.float64,
    np.int8, np.int16, np.int32, np.int64,
    np.uint8, np.uint16, np.uint32, np.uint64,
    np.bool_,
])
def test_dtypes(temp_file, dtype):
    if dtype == np.bool_:
        arr = np.random.choice([True, False], size=(20, 20))
    else:
        arr = np.random.randint(0, 100, size=(20, 20)).astype(dtype)
    save(arr, temp_file)
    loaded = load(temp_file)
    np.testing.assert_array_equal(arr, loaded)


@pytest.mark.parametrize("shape", [(10, 10, 10), (5, 6, 7, 8)])
def test_multidimensional(temp_file, shape):
    arr = np.random.randn(*shape).astype(np.float32)
    save(arr, temp_file)
    loaded = load(temp_file)
    np.testing.assert_array_equal(arr, loaded)


def test_large_array(temp_file):
    arr = np.random.randn(1000, 1000).astype(np.float32)  # ~4 МБ
    save(arr, temp_file)
    loaded = load(temp_file)
    np.testing.assert_array_equal(arr, loaded)


def test_non_contiguous(temp_file):
    arr = np.random.randn(100, 100).astype(np.float32)
    sliced = arr[::2, ::2]
    save(sliced, temp_file)
    loaded = load(temp_file)
    np.testing.assert_array_equal(sliced, loaded)


@pytest.mark.parametrize("accel", [
    ACCELERATION_MIN,
    ACCELERATION_DEFAULT,
    ACCELERATION_MAX,
    1, 5, 10, 16,
])
def test_acceleration_valid(temp_file, sample_array, accel):
    save(sample_array, temp_file, acceleration=accel)
    loaded = load(temp_file)
    np.testing.assert_array_equal(sample_array, loaded)


@pytest.mark.parametrize("bad_accel", [0, 17, -1, 100])
def test_acceleration_invalid(temp_file, sample_array, bad_accel):
    with pytest.raises(ValueError, match="acceleration must be between"):
        save(sample_array, temp_file, acceleration=bad_accel)


def test_acceleration_effect_on_size(temp_file, sample_array):
    sizes = {}
    for accel in [1, 8, 16]:
        save(sample_array, temp_file, acceleration=accel)
        sizes[accel] = os.path.getsize(temp_file)
        os.remove(temp_file)
    assert sizes[16] >= sizes[1], "Higher acceleration should produce larger file"

@pytest.mark.parametrize("shape", [(0,), (0, 5), (3, 0, 4), (0, 0)])
def test_empty_array(temp_file, shape):
    arr = np.empty(shape, dtype=np.float32)
    save(arr, temp_file)
    loaded = load(temp_file)
    np.testing.assert_array_equal(arr, loaded)
    assert loaded.shape == arr.shape
    assert loaded.dtype == arr.dtype


def test_empty_array_with_dtype(temp_file):
    arr = np.empty((0, 5), dtype=np.int64)
    save(arr, temp_file)
    loaded = load(temp_file)
    np.testing.assert_array_equal(arr, loaded)
    assert loaded.dtype == np.int64

def test_max_dims(temp_file):
    shape = (2,) * MAX_DIMS
    arr = np.random.randn(*shape).astype(np.float32)
    save(arr, temp_file)
    loaded = load(temp_file)
    np.testing.assert_array_equal(arr, loaded)


def test_exceed_max_dims(temp_file):
    shape = (2,) * (MAX_DIMS + 1)
    arr = np.random.randn(*shape).astype(np.float32)
    with pytest.raises(ValueError, match="max supported is"):
        save(arr, temp_file)

def test_load_nonexistent_file(tmp_path):
    with pytest.raises(IOError, match="Cannot open file for reading"):
        load(tmp_path / "missing-directory" / "path.npc")


def test_load_corrupted_file(temp_file):
    with open(temp_file, "wb") as f:
        f.write(b"GARBAGE")
    with pytest.raises(OSError, match="Failed to read header"):
        load(temp_file)


def test_load_invalid_magic(temp_file):
    arr = np.zeros((10,), dtype=np.float32)
    save(arr, temp_file)
    with open(temp_file, "r+b") as f:
        f.seek(80)
        f.write(b'\xEF\xBE\xAD\xDE')
    with pytest.raises(RuntimeError, match="Invalid file format"):
        load(temp_file)

def test_load_wrong_version(temp_file):
    arr = np.zeros((10,), dtype=np.float32)
    save(arr, temp_file)
    with open(temp_file, "r+b") as f:
        f.seek(84)
        f.write(b'\xFF\xFF\xFF\xFF')
    with pytest.raises(RuntimeError, match="Invalid file format"):
        load(temp_file)

def test_save_non_array(temp_file):
    with pytest.raises(TypeError, match="Expected a NumPy array"):
        save("not an array", temp_file)


def test_save_to_readonly_path(tmp_path):
    arr = np.zeros((10,), dtype=np.float32)
    parent = tmp_path / "not-a-directory"
    parent.write_text("regular file")
    with pytest.raises(IOError, match="Cannot open file for writing"):
        save(arr, parent / "file_that_cannot_be_created")

def test_module_constants():
    assert MAX_DIMS == 8
    assert VERSION == 1
    assert MAGIC == "LZNC"
    assert MAX_SIZE == 1024 * 1024 * 1024
    assert ACCELERATION_MIN == 1
    assert ACCELERATION_MAX == 16
    assert ACCELERATION_DEFAULT == 4

@pytest.mark.parametrize("dtype", [np.complex64, np.complex128])
def test_complex_dtypes(temp_file, dtype):
    arr = np.random.randn(20, 20).astype(dtype)
    save(arr, temp_file)
    loaded = load(temp_file)
    np.testing.assert_array_equal(arr, loaded)

def test_overwrite(temp_file, sample_array):
    save(sample_array, temp_file)
    new_arr = np.ones_like(sample_array)
    save(new_arr, temp_file)
    loaded = load(temp_file)
    np.testing.assert_array_equal(new_arr, loaded)

def test_compression_reduces_size(temp_file):
    arr = np.zeros((500, 500), dtype=np.float32)
    save(arr, temp_file)
    compressed_size = os.path.getsize(temp_file)
    uncompressed_size = arr.nbytes
    header_size = 96
    assert compressed_size < uncompressed_size + header_size, \
        f"Compressed {compressed_size} >= {uncompressed_size + header_size}"

def test_many_dims(temp_file):
    shape = (2, 3, 4, 5, 6, 7, 8)
    arr = np.random.randn(*shape).astype(np.float32)
    save(arr, temp_file)
    loaded = load(temp_file)
    np.testing.assert_array_equal(arr, loaded)

def test_metadata_preserved(temp_file):
    arr = np.arange(24).reshape(2, 3, 4).astype(np.int16)
    save(arr, temp_file)
    loaded = load(temp_file)
    assert loaded.shape == (2, 3, 4)
    assert loaded.dtype == np.int16
    np.testing.assert_array_equal(arr, loaded)

def test_inspect_valid_file():
    arr = np.random.randn(100, 100).astype(np.float32)
    with tempfile.NamedTemporaryFile(suffix=".npc", delete=False) as f:
        path = f.name

    try:
        save(arr, path)
        info = inspect(path)

        assert isinstance(info, dict)
        assert "magic" in info
        assert "version" in info
        assert "ndim" in info
        assert "dtype" in info
        assert "uncompressed_size" in info
        assert "compressed_size" in info
        assert "shape" in info

        assert info["magic"] == 0x4C5A4E43  # "LZNC"
        assert info["version"] == 1
        assert info["ndim"] == 2
        assert info["dtype"] == np.dtype(np.float32).num  # 11
        assert info["uncompressed_size"] >= 0
        assert info["shape"] == (100, 100)
        assert info["compressed_size"] > 0

    finally:
        if os.path.exists(path):
            os.remove(path)


def test_inspect_empty_array():
    arr = np.array([]).astype(np.float32)
    with tempfile.NamedTemporaryFile(suffix=".npc", delete=False) as f:
        path = f.name

    try:
        save(arr, path)
        info = inspect(path)

        assert info["ndim"] == 1
        assert info["shape"] == (0,)
        assert info["uncompressed_size"] == 0
        assert info["compressed_size"] == 0

    finally:
        if os.path.exists(path):
            os.remove(path)


def test_inspect_different_dtypes():
    dtypes = [
        np.float32, np.float64,
        np.int8, np.int16, np.int32, np.int64,
        np.uint8, np.uint16, np.uint32, np.uint64,
        np.bool_
    ]

    for dtype in dtypes:
        if dtype == np.bool_:
            arr = np.random.choice([True, False], size=(10, 10))
        else:
            arr = np.random.randint(0, 100, size=(10, 10)).astype(dtype)

        with tempfile.NamedTemporaryFile(suffix=".npc", delete=False) as f:
            path = f.name

        try:
            save(arr, path)
            info = inspect(path)
            assert info["dtype"] == np.dtype(dtype).num
            assert info["shape"] == (10, 10)
            assert info["uncompressed_size"] > 0
        finally:
            if os.path.exists(path):
                os.remove(path)


def test_inspect_multidimensional():
    shapes = [(10, 10, 10), (5, 6, 7, 8), (3, 4, 5, 6, 7)]

    for shape in shapes:
        arr = np.random.randn(*shape).astype(np.float32)
        with tempfile.NamedTemporaryFile(suffix=".npc", delete=False) as f:
            path = f.name

        try:
            save(arr, path)
            info = inspect(path)
            assert info["ndim"] == len(shape)
            assert info["shape"] == shape
            assert info["uncompressed_size"] == np.prod(shape) * 4
        finally:
            if os.path.exists(path):
                os.remove(path)


def test_inspect_non_contiguous():
    arr = np.random.randn(50, 50).astype(np.float32)
    sliced = arr[::2, ::2]

    with tempfile.NamedTemporaryFile(suffix=".npc", delete=False) as f:
        path = f.name

    try:
        save(sliced, path)
        info = inspect(path)
        assert info["shape"] == (25, 25)
        assert info["uncompressed_size"] == 25 * 25 * 4
    finally:
        if os.path.exists(path):
            os.remove(path)


def test_inspect_nonexistent_file(tmp_path):
    with pytest.raises(IOError, match="Cannot open file for reading"):
        inspect(tmp_path / "missing-directory" / "path.npc")


def test_inspect_invalid_file():
    with tempfile.NamedTemporaryFile(suffix=".txt", delete=False) as f:
        path = f.name
        f.write(b"This is not a numpy-cache file")

    try:
        with pytest.raises(OSError, match="Failed to read header"):
            inspect(path)
    finally:
        if os.path.exists(path):
            os.remove(path)


def test_inspect_corrupted_header():
    arr = np.random.randn(10, 10).astype(np.float32)
    with tempfile.NamedTemporaryFile(suffix=".npc", delete=False) as f:
        path = f.name

    try:
        save(arr, path)

        with open(path, "r+b") as f:
            f.seek(0)
            f.write(b"\x00\x01\x02\x03")

        info = inspect(path)
        assert isinstance(info, dict)
    finally:
        if os.path.exists(path):
            os.remove(path)


def test_inspect_very_large_ndim():
    arr = np.random.randn(10, 10).astype(np.float32)
    with tempfile.NamedTemporaryFile(suffix=".npc", delete=False) as f:
        path = f.name

    try:
        save(arr, path)

        with open(path, "r+b") as f:
            f.seek(88)
            f.write(b"\xFF\xFF\xFF\xFF")

        try:
            info = inspect(path)
            assert info["ndim"] > 1000
        except (MemoryError, OverflowError, ValueError, SystemError):
            pass

    finally:
        if os.path.exists(path):
            os.remove(path)


def test_unicode_path(tmp_path):
    arr = np.arange(12, dtype=np.float32).reshape(3, 4)
    path = tmp_path / "\u4e2d\u6587-\u0442\u0435\u0441\u0442.npc"

    save(arr, path)
    loaded = load(path)

    np.testing.assert_array_equal(arr, loaded)
    assert inspect(path)["shape"] == (3, 4)


def test_inspect_acceleration_parameter():
    accelerations = [1, 4, 16]

    for accel in accelerations:
        arr = np.random.randn(100, 100).astype(np.float32)
        with tempfile.NamedTemporaryFile(suffix=".npc", delete=False) as f:
            path = f.name

        try:
            save(arr, path, acceleration=accel)
            info = inspect(path)
            assert info["shape"] == (100, 100)
            assert info["dtype"] == np.dtype(np.float32).num
            assert info["compressed_size"] > 0
        finally:
            if os.path.exists(path):
                os.remove(path)