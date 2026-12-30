# Build the C++ compiler once before testing: CMake configure + incremental
# build into target/build (first full build takes a few minutes).
BUILD = cmake -S . -B target/build -DCMAKE_BUILD_TYPE=Release && \
    cmake --build target/build --parallel 1

# Semantic check: exit 0 to accept {source}, 1 to reject it.
SEMANTIC = ./target/build/rx {source}

# Emit LLVM IR.
IR = ./target/build/rx --emit-llvm {source} -o {output}

# Emit RV32IM assembly with the all-stack backend.
CODEGEN = ./target/build/rx --emit-asm {source} -o {output}

# Run RV32IM assembly in REIMU.
RUN = xmake run -P vendor/REIMU reimu --memory=256M --stack=1M \
    -f {output} -o {stdout} -p {profile} 1>&2
