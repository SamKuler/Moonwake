"""Generate a synthetic left/right SOFA regression fixture with netCDF4 1.7.2."""
from pathlib import Path

from netCDF4 import Dataset
import numpy as np


with Dataset(Path(__file__).with_name("asymmetric.sofa"), "w", format="NETCDF4_CLASSIC") as f:
    f.Conventions = "SOFA"
    f.SOFAConventions = "SimpleFreeFieldHRIR"
    f.DataType = "FIR"
    for name, size in zip("ICREMN", (1, 3, 2, 1, 6, 16)):
        f.createDimension(name, size)

    variables = []

    def variable(name, dimensions, values, coordinates=None):
        data = f.createVariable(name, "f8", tuple(dimensions), zlib=True)
        variables.append((data, values))
        if coordinates:
            data.Type = coordinates
            data.Units = "degree, degree, metre" if coordinates == "spherical" else "metre"
        return data

    variable("EmitterPosition", "ECI", [0, 0, 0], "cartesian")
    variable("ReceiverPosition", "RCI", [0, 0.09, 0, 0, -0.09, 0], "cartesian")
    angles = [(0, 0), (90, 0), (180, 0), (270, 0), (0, 90), (0, -90)]
    variable("SourcePosition", "MC", [[a, e, 1] for a, e in angles], "spherical")
    variable("Data.SamplingRate", "I", [48000]).Units = "hertz"
    variable("Data.Delay", "MR", [[0, 0], [0, 24], [0, 0], [12, 0], [0, 0], [0, 0]])
    impulse = np.zeros((6, 2, 16))
    impulse[:, :, 2] = [[0.5, 0.5], [1, 0.3], [0.2, 0.2], [0.25, 0.8], [0.6, 0.4], [0.3, 0.5]]
    variable("Data.IR", "MRN", impulse)

    for data, values in variables:
        data[:] = np.array(values).reshape(data.shape)
