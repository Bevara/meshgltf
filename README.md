# meshgltf
This filter reads glTF 2.0 models (GLB, or glTF with its data inside) and passes them on to mesh3d, which draws them as a picture or as an interactive scene.

Name both filters: `with="meshgltf_1;mesh3d_1"`. The model goes from one to the other as it is
in memory, without a file format between them; see
[mesh3d](https://github.com/Bevara/mesh3d) for how it is drawn.

| Read | Not read |
|---|---|
| GLB, or glTF with its data inside; materials, JPEG and PNG textures, skins and morph targets at rest; with [meshdraco](https://github.com/Bevara/meshdraco) or [meshopt](https://github.com/Bevara/meshopt) named too, geometry compressed with Draco or meshopt | data in other files, animations |

## Requirements

[CMake](https://cmake.org/) is used as a build system. To install it, follow
[Debian build instructions](developing_in_debian.md).

[Emscripten SDK](https://emscripten.org/) is required for building
WebAssembly artifacts. To install it, follow the
[Download and Install](https://emscripten.org/docs/getting_started/downloads.html)
guide:

```bash
cd $OPT

# Get the emsdk repo.
git clone https://github.com/emscripten-core/emsdk.git

# Enter that directory.
cd emsdk

# Download and install the latest SDK tools.
./emsdk install latest

# Make the "latest" SDK "active" for the current user. (writes ~/.emscripten file)
./emsdk activate latest
```

## Building the accessor

```bash
# Setup EMSDK and other environment variables. In practice EMSDK is set to be
# $OPT/emsdk.
source $OPT/emsdk/emsdk_env.sh

# Assuming you are in the root level of the cloned repo :
emcmake cmake .
emmake make
```

Once built, you can use and distribute meshgltf_1.wasm with your universal tags.

## Documentation

For more details, please visit our documentation at https://bevara.com/documentation/develop/.
