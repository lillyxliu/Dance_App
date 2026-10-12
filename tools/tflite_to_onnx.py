# Converts a MediaPipe .tflite model to ONNX with tf2onnx, working around two problems:
#  1. The TFLite interpreter segfaults under x64 emulation on Windows ARM. tf2onnx only uses it
#     to refine tensor shapes, catches Python exceptions from it, and falls back to the shapes
#     stored in the file, so it is replaced with something that raises.
#  2. pose_detection.tflite stores its conv weights as sparse float16 tensors that DENSIFY ops
#     expand at runtime; tf2onnx supports neither. The weights are densified here (following
#     TFLite's FormatConverter::SparseToDense) and DENSIFY becomes an Identity.
# Usage: python tflite_to_onnx.py <tf2onnx.convert arguments, including --tflite PATH>
import sys

import numpy as np
import tensorflow as tf
from tensorflow.python.framework import tensor_util
from tf2onnx import convert
from tf2onnx.handler import tfl_op
from tf2onnx.tflite.DimensionType import DimensionType
from tf2onnx.tflite.Int32Vector import Int32Vector
from tf2onnx.tflite.Model import Model
from tf2onnx.tflite.SparseIndexVector import SparseIndexVector
from tf2onnx.tflite.TensorType import TensorType
from tf2onnx.tflite.Uint16Vector import Uint16Vector
from tf2onnx.tflite.Uint8Vector import Uint8Vector


def _no_interpreter(*args, **kwargs):
    raise RuntimeError("TFLite interpreter disabled (it crashes under x64 emulation)")


tf.lite.Interpreter = _no_interpreter


@tfl_op("TFL_DENSIFY", tf_op="Identity")
class TflDensifyOp:
    @classmethod
    def to_tf(cls, ctx, node, **kwargs):
        pass


_NUMPY_TYPES = {
    TensorType.FLOAT32: np.float32,
    TensorType.FLOAT16: np.float16,
    TensorType.INT8: np.int8,
    TensorType.INT32: np.int32,
}
_INDEX_VECTORS = {
    SparseIndexVector.Int32Vector: Int32Vector,
    SparseIndexVector.Uint16Vector: Uint16Vector,
    SparseIndexVector.Uint8Vector: Uint8Vector,
}


def _index_array(table, kind):
    vector = _INDEX_VECTORS[kind]()
    vector.Init(table.Bytes, table.Pos)
    return vector.ValuesAsNumpy().astype(np.int64)


def _densify(tensor, values):
    sparsity = tensor.Sparsity()
    if sparsity.BlockMapLength() > 0:
        raise NotImplementedError(f"block-sparse tensor {tensor.Name().decode()}")
    order = sparsity.TraversalOrderAsNumpy().tolist()
    levels = []  # per traversal level: (dense size, None, None) or (None, segments, indices)
    for i in range(sparsity.DimMetadataLength()):
        meta = sparsity.DimMetadata(i)
        if meta.Format() == DimensionType.DENSE:
            levels.append((meta.DenseSize(), None, None))
        else:
            levels.append((None, _index_array(meta.ArraySegments(), meta.ArraySegmentsType()),
                           _index_array(meta.ArrayIndices(), meta.ArrayIndicesType())))

    dense = np.zeros(tensor.ShapeAsNumpy().tolist(), dtype=values.dtype)
    index = [0] * dense.ndim
    source = iter(values)

    def populate(level, prev):
        if level == len(levels):
            dense[tuple(index)] = next(source)
            return
        size, segments, indices = levels[level]
        dim = order[level]
        if segments is None:
            for i in range(size):
                index[dim] = i
                populate(level + 1, prev * size + i)
        else:
            for k in range(segments[prev], segments[prev + 1]):
                index[dim] = indices[k]
                populate(level + 1, k)

    populate(0, 0)
    return dense


def _dense_constants(path):
    """Maps each sparse constant's raw bytes to its dense array."""
    model = Model.GetRootAsModel(open(path, "rb").read(), 0)
    dense = {}
    for s in range(model.SubgraphsLength()):
        graph = model.Subgraphs(s)
        for i in range(graph.TensorsLength()):
            tensor = graph.Tensors(i)
            if tensor.Sparsity() is None:
                continue
            raw = model.Buffers(tensor.Buffer()).DataAsNumpy().tobytes()
            dense[raw] = _densify(tensor, np.frombuffer(raw, dtype=_NUMPY_TYPES[tensor.Type()]))
    return dense


_dense = _dense_constants(sys.argv[sys.argv.index("--tflite") + 1])
_make_ndarray = tensor_util.MakeNdarray


def _make_ndarray_densified(proto):
    dense = _dense.get(proto.tensor_content)
    if dense is not None and tuple(d.size for d in proto.tensor_shape.dim) == dense.shape:
        return dense
    return _make_ndarray(proto)


tensor_util.MakeNdarray = _make_ndarray_densified
if _dense:
    print(f"Densified {len(_dense)} sparse weight tensors", file=sys.stderr)

convert.main()
