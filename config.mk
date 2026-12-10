# Build the C++ compiler once before testing: CMake configure + incremental
# build into target/build (first full build takes a few minutes).
BUILD = cmake -S . -B target/build -DCMAKE_BUILD_TYPE=Release && \
    cmake --build target/build --parallel 1

# Semantic check: exit 0 to accept {source}, 1 to reject it.
SEMANTIC = ./target/build/rx {source}

# Emit LLVM IR, lower it to RV32IM assembly, then remove unsupported debug metadata.
IR = ./target/build/rx --emit-llvm {source} -o {output}.ll

CODEGEN = ./target/build/rx --emit-llvm {source} -o {output}.ll && \
    clang -S -x ir {output}.ll -o {output} --target=riscv32-unknown-none-elf \
    -march=rv32im -mabi=ilp32 -mllvm -riscv-no-aliases && \
    $(PYTHON) scripts/strip_asm_debug.py {output}

# Run RV32IM assembly in REIMU.
RUN = xmake run -P vendor/REIMU reimu --memory=256M --stack=1M \
    -f {output} -o {stdout} -p {profile} 1>&2
