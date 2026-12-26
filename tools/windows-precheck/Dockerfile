# Cross-compile toolchain for the Windows build precheck (see ../windows-precheck.sh).
# debian trixie-slim and the SDL tarball are pinned by digest
FROM debian:trixie-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979
RUN apt-get update && apt-get install -y --no-install-recommends \
      ca-certificates curl git cmake ninja-build pkg-config make xz-utils \
      gcc-mingw-w64-x86-64-posix g++-mingw-w64-x86-64-posix mingw-w64-tools \
      clang lld \
    && rm -rf /var/lib/apt/lists/*
ARG SDL_VERSION=3.2.14
ARG SDL_SHA256=b7e7dc05011b88c69170fe18935487b2559276955e49113f8c1b6b72c9b79c1f
RUN curl -fsSL -o /tmp/sdl.tar.gz https://github.com/libsdl-org/SDL/releases/download/release-${SDL_VERSION}/SDL3-${SDL_VERSION}.tar.gz \
 && echo "${SDL_SHA256}  /tmp/sdl.tar.gz" | sha256sum -c - \
 && tar xzf /tmp/sdl.tar.gz -C /tmp && rm /tmp/sdl.tar.gz
COPY *.cmake /tmp/
RUN cmake -S /tmp/SDL3-${SDL_VERSION} -B /tmp/sdl-bld -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_TOOLCHAIN_FILE=/tmp/mingw-toolchain.cmake -DCMAKE_INSTALL_PREFIX=/opt/sdl3-mingw \
      -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_SHARED=ON -DSDL_STATIC=OFF \
 && cmake --build /tmp/sdl-bld && cmake --install /tmp/sdl-bld && rm -rf /tmp/sdl-bld /tmp/SDL3-*
