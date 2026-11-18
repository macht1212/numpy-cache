#include <Python.h>
#include <numpy/arrayobject.h>
#include <lz4.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <limits.h>
#include <errno.h>

#if defined(_WIN32)
#  include <wchar.h>
#endif

#define CACHE_MAGIC               0x4C5A4E43
#define CACHE_VERSION             1
#define MAX_DIMS                  8
#define MAX_SIZE                  1024ULL * 1024 * 1024
/* NOTE: the bundled LZ4 headers already own the LZ4_ACCELERATION_* macro
 * names, so they must not be (re)defined here without clearing them first. */
#undef LZ4_ACCELERATION_DEFAULT
#undef LZ4_ACCELERATION_MIN
#undef LZ4_ACCELERATION_MAX
#define LZ4_ACCELERATION_DEFAULT  4
#define LZ4_ACCELERATION_MIN      1
#define LZ4_ACCELERATION_MAX      16

/* Python only added this public cast helper in 3.13. */
#ifndef PyCFunction_CAST
#  define PyCFunction_CAST(func) ((PyCFunction)(void (*)(void))(func))
#endif

#pragma pack(push, 1)
typedef struct {
  uint64_t uncompressed_size;
  uint64_t compressed_size;
  uint64_t shape[MAX_DIMS];
  uint32_t magic;
  uint32_t version;
  uint32_t ndim;
  uint32_t dtype;
} CacheHeader;
#pragma pack(pop)

/*
 * Open a Python filesystem path.
 *
 * The path arrives as bytes encoded with Python's filesystem encoding.  On
 * Windows the narrow fopen() uses the active ANSI code page, so non-ASCII
 * paths must go through _wfopen() with a UTF-16 path instead.
 */
static FILE* cache_fopen(PyObject* path, const char* mode) {
#if defined(_WIN32)
  PyObject* unicode_path = PyUnicode_DecodeFSDefaultAndSize(
      PyBytes_AS_STRING(path), PyBytes_GET_SIZE(path));
  if (!unicode_path) {
    return NULL;
  }

  wchar_t* wide_path = PyUnicode_AsWideCharString(unicode_path, NULL);
  Py_DECREF(unicode_path);
  if (!wide_path) {
    return NULL;
  }

  wchar_t wide_mode[4];
  size_t mode_len = strlen(mode);
  if (mode_len >= sizeof(wide_mode) / sizeof(wide_mode[0])) {
    PyMem_Free(wide_path);
    PyErr_SetString(PyExc_ValueError, "Invalid file mode");
    return NULL;
  }
  for (size_t i = 0; i <= mode_len; ++i) {
    wide_mode[i] = (wchar_t)(unsigned char)mode[i];
  }

  FILE* file = _wfopen(wide_path, wide_mode);
  PyMem_Free(wide_path);
  return file;
#else
  return fopen(PyBytes_AS_STRING(path), mode);
#endif
}

static void set_open_error(const char* action) {
  if (!PyErr_Occurred()) {
    PyErr_Format(PyExc_IOError, "Cannot open file for %s: %s",
                 action, strerror(errno));
  }
}

static PyArrayObject* ensure_contiguous(PyObject* obj) {
  if (!PyArray_Check(obj)) {
    PyErr_SetString(PyExc_TypeError, "Expected a NumPy array");
    return NULL;
  }
  PyArrayObject* arr = (PyArrayObject*)obj;
  if (PyArray_IS_C_CONTIGUOUS(arr)) {
    Py_INCREF(arr);
    return arr;
  }
  PyArrayObject* copy = (PyArrayObject*)PyArray_NewCopy(arr, NPY_CORDER);
  if (!copy) {
    PyErr_SetString(PyExc_RuntimeError, "Failed to make a contiguous copy of the array");
    return NULL;
  }
  return copy;
}

static int write_cache_file(PyObject* path, const CacheHeader* header, const void* compressed_data) {
  FILE* f = cache_fopen(path, "wb");
  if (!f) {
    set_open_error("writing");
    return -1;
  }
  
  if (setvbuf(f, NULL, _IOFBF, 1 << 20) != 0) {
    PyErr_WarnEx(PyExc_RuntimeWarning, "Failed to set buffer for file, continuing", 1);
  };

  if (fwrite(header, sizeof(CacheHeader), 1, f) != 1) {
    PyErr_SetString(PyExc_IOError, "Failed to write header");
    fclose(f);
    return -1;
  }

  if (header->compressed_size > 0) {
    size_t to_write = (size_t)header->compressed_size;
    size_t written = fwrite(compressed_data, 1, to_write, f);
    if (written != to_write) {
      PyErr_Format(PyExc_OSError,
                   "Failed to write compressed data: wrote %zu of %llu bytes, errno=%d (%s), ferror=%d",
                   written,
                   (unsigned long long)header->compressed_size,
                   errno, strerror(errno),
                   ferror(f));
      fclose(f);
      return -1;
    }
  }

  if (fflush(f) != 0) {
    PyErr_Format(PyExc_OSError, "Failed to flush file: %s", strerror(errno));
    fclose(f);
    return -1;
  }

  if (fclose(f) != 0) {
    PyErr_Format(PyExc_OSError, "Failed to close file: %s", strerror(errno));
    return -1;
  }
  return 0;
}

static int read_cache_file(PyObject* path, CacheHeader* header, void** compressed_data) {
  FILE* f = cache_fopen(path, "rb");
  if (!f) {
    set_open_error("reading");
    return -1;
  }

  if (setvbuf(f, NULL, _IOFBF, 1 << 20) != 0) {
    PyErr_WarnEx(PyExc_RuntimeWarning, "Failed to set buffer for file, continuing", 1);
  };

  if (fread(header, sizeof(CacheHeader), 1, f) != 1) {
    PyErr_SetString(PyExc_IOError, "Failed to read header");
    fclose(f);
    return -1;
  }

  if (header->magic != CACHE_MAGIC || header->version != CACHE_VERSION) {
    PyErr_SetString(PyExc_RuntimeError, "Invalid file format");
    fclose(f);
    return -1;
  }

  if (header->compressed_size > MAX_SIZE) {
    PyErr_SetString(PyExc_RuntimeError, "Compressed size too large (>1GB)");
    fclose(f);
    return -1;
  }

  *compressed_data = NULL;

  if (header->compressed_size > 0) {
    *compressed_data = malloc((size_t)header->compressed_size);
    if (!*compressed_data) {
      PyErr_NoMemory();
      fclose(f);
      return -1;
    }

    size_t read = fread(*compressed_data, 1, (size_t)header->compressed_size, f);
    if (read != (size_t)header->compressed_size) {
      PyErr_SetString(PyExc_IOError, "Failed to read compressed data");
      free(*compressed_data);
      *compressed_data = NULL;
      fclose(f);
      return -1;
    }
  }

  if (fclose(f) != 0) {
    PyErr_Format(PyExc_OSError, "Failed to close file: %s", strerror(errno));
    free(*compressed_data);
    *compressed_data = NULL;
    return -1;
  }
  return 0;
}

static PyObject* shape_to_tuple(const CacheHeader* header) {
  PyObject* shape_tuple = PyTuple_New(header->ndim);
  if (!shape_tuple) return NULL;
  
  for (uint32_t i = 0; i < header->ndim; ++i) {
      PyObject* item = PyLong_FromUnsignedLongLong(header->shape[i]);
      if (!item) {
          Py_DECREF(shape_tuple);
          return NULL;
      }
      PyTuple_SetItem(shape_tuple, i, item);
  }
  return shape_tuple;
}

static PyArrayObject* create_array_from_header(const CacheHeader* header, PyArray_Descr* descr, void* data, int empty) {
  if (!descr) {
    PyErr_SetString(PyExc_RuntimeError, "Invalid descriptor");
    return NULL;
  }

  npy_intp dims[MAX_DIMS];
  for (uint32_t i = 0; i < header->ndim; ++i) {
    dims[i] = (npy_intp)header->shape[i];
  }

  void* array_data = empty ? NULL : data;

  PyArrayObject* arr = (PyArrayObject*)PyArray_NewFromDescr(
    &PyArray_Type,
    descr,
    (int)header->ndim,
    dims,
    NULL,
    array_data,
    NPY_ARRAY_OWNDATA,
    NULL
  );

  if (!arr) {
    PyErr_SetString(PyExc_RuntimeError, "Failed to create NumPy array");
  }
  return arr;
}

static PyArray_Descr* validate_header(const CacheHeader* header) {
  if (header->uncompressed_size > MAX_SIZE) {
    PyErr_SetString(PyExc_RuntimeError, "Uncompressed size too large (>1GB)");
    return NULL;
  }

  if (header->uncompressed_size > INT_MAX) {
    PyErr_SetString(PyExc_RuntimeError, "Uncompressed size too large for LZ4");
    return NULL;
  }

  if (header->compressed_size > MAX_SIZE) {
    PyErr_SetString(PyExc_RuntimeError, "Compressed size too large (>1GB)");
    return NULL;
  }

  if (header->ndim > MAX_DIMS) {
    PyErr_Format(PyExc_ValueError, "ndim %u exceeds MAX_DIMS %d", header->ndim, MAX_DIMS);
    return NULL;
  }

  PyArray_Descr* descr = PyArray_DescrFromType((int)header->dtype);
  if (!descr) {
    PyErr_SetString(PyExc_RuntimeError, "Unsupported dtype");
    return NULL;
  }

  npy_intp expected_size = (npy_intp)PyDataType_ELSIZE(descr);
  for (uint32_t i = 0; i < header->ndim; ++i) {
    if (header->shape[i] > 0 && (size_t)expected_size > SIZE_MAX / (size_t)header->shape[i]) {
      PyErr_SetString(PyExc_RuntimeError, "Array size overflow");
      Py_DECREF(descr);
      return NULL;
    }
    expected_size *= header->shape[i];
  }

  if ((uint64_t)expected_size != header->uncompressed_size) {
    PyErr_Format(PyExc_RuntimeError,
                 "Size mismatch: expected %llu bytes, but uncompressed_size is %llu",
                 (unsigned long long)expected_size,
                 (unsigned long long)header->uncompressed_size);
    Py_DECREF(descr);
    return NULL;
  }

  return descr;
}

static PyObject* header_to_dict(const CacheHeader* header) {
  PyObject* dict = PyDict_New();
  if (!dict) return NULL;
  
  PyDict_SetItemString(dict, "magic", PyLong_FromUnsignedLong(header->magic));
  PyDict_SetItemString(dict, "version", PyLong_FromUnsignedLong(header->version));
  PyDict_SetItemString(dict, "ndim", PyLong_FromUnsignedLong(header->ndim));
  PyDict_SetItemString(dict, "dtype", PyLong_FromUnsignedLong(header->dtype));
  PyDict_SetItemString(dict, "uncompressed_size", PyLong_FromUnsignedLongLong(header->uncompressed_size));
  PyDict_SetItemString(dict, "compressed_size", PyLong_FromUnsignedLongLong(header->compressed_size));
  
  PyObject* shape_tuple = shape_to_tuple(header);
  if (!shape_tuple) {
      Py_DECREF(dict);
      return NULL;
  }
  PyDict_SetItemString(dict, "shape", shape_tuple);
  Py_DECREF(shape_tuple);
  
  return (PyObject*)dict;
}

static PyObject* cache_save(PyObject* self, PyObject* args, PyObject* kwargs) {
  (void)self;
  PyObject* obj = NULL;
  PyObject* path_obj = NULL;
  PyObject* path = NULL;
  PyArrayObject* arr = NULL;
  void* compressed_data = NULL;
  int acceleration = LZ4_ACCELERATION_DEFAULT;
  int result = -1;

  static char* kwlist[] = {"array", "path", "acceleration", NULL};
  if (!PyArg_ParseTupleAndKeywords(args, kwargs, "OO|i", kwlist,
                                   &obj, &path_obj, &acceleration))
    return NULL;

  if (acceleration < LZ4_ACCELERATION_MIN || acceleration > LZ4_ACCELERATION_MAX) {
    PyErr_Format(PyExc_ValueError, 
                     "acceleration must be between %d and %d, got %d",
                     LZ4_ACCELERATION_MIN, LZ4_ACCELERATION_MAX, 
                     acceleration);
    return NULL;
  }

  if (!PyUnicode_FSConverter(path_obj, &path)) return NULL;

  arr = ensure_contiguous(obj);
  if (!arr) goto done;

  npy_intp ndim = PyArray_NDIM(arr);
  if (ndim > MAX_DIMS) {
    PyErr_Format(PyExc_ValueError, "Array has %d dimensions, max supported is %d", (int)ndim, MAX_DIMS);
    goto done;
  }

  npy_intp* shape = PyArray_DIMS(arr);
  npy_intp total_size = PyArray_NBYTES(arr);
  int dtype_num = PyArray_TYPE(arr);
  void* data = PyArray_DATA(arr);

  if (total_size > INT_MAX) {
    PyErr_SetString(PyExc_ValueError, "Array too large for LZ4 compression (max 1GB)");
    goto done;
  }

  CacheHeader header;
  memset(&header, 0, sizeof(header));
  header.magic = CACHE_MAGIC;
  header.version = CACHE_VERSION;
  header.ndim = (uint32_t)ndim;
  for (int i = 0; i < ndim; ++i) header.shape[i] = (uint64_t)shape[i];
  header.dtype = (uint32_t)dtype_num;
  header.uncompressed_size = (uint64_t)total_size;

  if (total_size == 0) {
    header.compressed_size = 0;
    result = write_cache_file(path, &header, NULL);
    goto done;
  }

  int max_compressed_size = LZ4_compressBound((int)total_size);
  if (max_compressed_size <= 0) {
    PyErr_SetString(PyExc_RuntimeError, "Invalid LZ4 compression bound");
    goto done;
  }

  compressed_data = malloc((size_t)max_compressed_size);
  if (!compressed_data) {
    PyErr_NoMemory();
    goto done;
  }

  int compressed_size = LZ4_compress_fast((const char*)data, (char*)compressed_data,
                                          (int)total_size, max_compressed_size, acceleration);
  if (compressed_size <= 0) {
    PyErr_SetString(PyExc_RuntimeError, "LZ4 compression failed");
    goto done;
  }

  if (compressed_size > max_compressed_size) {
    PyErr_SetString(PyExc_RuntimeError, "LZ4 compressed size exceeds bound");
    goto done;
  }

  header.compressed_size = (uint64_t)compressed_size;
  result = write_cache_file(path, &header, compressed_data);

done:
  free(compressed_data);
  Py_XDECREF(arr);
  Py_XDECREF(path);
  if (result != 0) return NULL;
  Py_RETURN_NONE;
}

static PyObject* cache_load(PyObject* self, PyObject* args) {
    (void)self;
    PyObject* path = NULL;
    if (!PyArg_ParseTuple(args, "O&", PyUnicode_FSConverter, &path))
        return NULL;

    CacheHeader header;
    void* compressed_data = NULL;
    void* decompressed_data = NULL;
    PyArray_Descr* descr = NULL;
    PyArrayObject* arr = NULL;
    int result = -1;

    if (read_cache_file(path, &header, &compressed_data) != 0)
        goto done;

    descr = validate_header(&header);
    if (!descr)
        goto done;

    if (header.uncompressed_size == 0) {
        arr = create_array_from_header(&header, descr, NULL, 1);
        descr = NULL;  /* PyArray_NewFromDescr steals the reference */
        if (!arr)
            goto done;
        result = 0;
        goto done;
    }

    decompressed_data = malloc((size_t)header.uncompressed_size);
    if (!decompressed_data) {
        PyErr_NoMemory();
        goto done;
    }

    int decompressed_size = LZ4_decompress_safe(
        (const char*)compressed_data,
        (char*)decompressed_data,
        (int)header.compressed_size,
        (int)header.uncompressed_size
    );

    if (decompressed_size < 0) {
        PyErr_SetString(PyExc_RuntimeError, "LZ4 decompression failed");
        goto done;
    }

    if ((uint64_t)decompressed_size != header.uncompressed_size) {
        PyErr_SetString(PyExc_RuntimeError, "Decompressed size mismatch");
        goto done;
    }

    arr = create_array_from_header(&header, descr, decompressed_data, 0);
    descr = NULL;  /* PyArray_NewFromDescr steals the reference */
    if (!arr)
        goto done;

    decompressed_data = NULL;  /* array owns the buffer from now on */
    result = 0;

done:
    free(compressed_data);
    if (result != 0) {
        free(decompressed_data);
        Py_XDECREF(descr);
    }
    Py_XDECREF(path);
    if (result != 0)
        return NULL;
    return (PyObject*)arr;
}

static PyObject* inspect_header(PyObject* self, PyObject* args) {
  (void)self;
  PyObject* path = NULL;
  if (!PyArg_ParseTuple(args, "O&", PyUnicode_FSConverter, &path))
    return NULL;

  FILE* f = cache_fopen(path, "rb");
  if (!f) {
    set_open_error("reading");
    Py_DECREF(path);
    return NULL;
  }

  CacheHeader header;
  if (fread(&header, sizeof(CacheHeader), 1, f) != 1) {
    PyErr_SetString(PyExc_IOError, "Failed to read header (file too short or corrupt)");
    fclose(f);
    Py_DECREF(path);
    return NULL;
  }
  fclose(f);

  if (header.ndim > MAX_DIMS) {
    PyErr_Format(PyExc_ValueError, "ndim %u exceeds MAX_DIMS %d", header.ndim, MAX_DIMS);
    Py_DECREF(path);
    return NULL;
  }

  PyObject* result = header_to_dict(&header);
  Py_DECREF(path);
  return result;
}

static PyMethodDef CacheMethods[] = {
  {"save", PyCFunction_CAST(cache_save), METH_VARARGS | METH_KEYWORDS,
    "Save a NumPy array with LZ4 compression.\n"
    "Parameters:\n"
    "  array : numpy.ndarray\n"
    "  path  : str\n"
    "  acceleration : int, optional (default: 4)\n"
    "    LZ4 compression acceleration (1-16).\n"
    "    Lower = better compression, higher = faster.\n"
    "    Recommended: 1-8 for balance.\n"
    "Returns:\n"
    "  None\n"
    "Note: Array must be < 1GB for LZ4 compression."
  },
  {"load", cache_load, METH_VARARGS, 
    "Load a NumPy array from a cache file.\n"
    "Parameters:\n"
    "  path : str\n"
    "Returns:\n"
    "  numpy.ndarray\n"
    "Raises:\n"
    "  RuntimeError on invalid or corrupted file."
  },
  {"inspect", inspect_header, METH_VARARGS,
     "Read and display the header of a cache file without loading the data.\n"
     "Returns:\n A dictionary with magic, version, ndim, dtype, shape, sizes.\n"
  },
  {NULL, NULL, 0, NULL}
};

static struct PyModuleDef cachemodule = {
  PyModuleDef_HEAD_INIT,
  "_cache",
  "High-performance cache for NumPy arrays using LZ4 compression.\n"
  "Only little-endian systems are supported.",
  -1,
  CacheMethods,
  NULL,
  NULL,
  NULL,
  NULL
};

PyMODINIT_FUNC PyInit__cache(void) {
  import_array();
  PyObject* module = PyModule_Create(&cachemodule);
  if (!module) return NULL;

  PyModule_AddIntConstant(module, "MAX_DIMS", MAX_DIMS);
  PyModule_AddIntConstant(module, "VERSION", CACHE_VERSION);
  PyModule_AddStringConstant(module, "MAGIC", "LZNC");
  PyModule_AddIntConstant(module, "MAX_SIZE", (long)MAX_SIZE);

  PyModule_AddIntConstant(module, "ACCELERATION_MIN", LZ4_ACCELERATION_MIN);
  PyModule_AddIntConstant(module, "ACCELERATION_MAX", LZ4_ACCELERATION_MAX);
  PyModule_AddIntConstant(module, "ACCELERATION_DEFAULT", LZ4_ACCELERATION_DEFAULT);

  return module;
}
