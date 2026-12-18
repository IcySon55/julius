#!/usr/bin/env bash

set -e

function get_sdl_lib_url {
  local MODULE=$1
  local VERSION=$2
  local EXT=$3
  if [[ "$MODULE" == "SDL2_mixer" ]]
  then
    local SDL_URL_PATH="projects/SDL_mixer/release"
  else
    local SDL_URL_PATH="release"
  fi
  SDL_LIB_URL="https://www.libsdl.org/$SDL_URL_PATH/$MODULE-$VERSION.$EXT"
}

function install_sdl_lib {
  local MODULE=$1
  local VERSION=$2
  local CONFIGURE_OPTIONS=$3
  if [ ! -z "$4" ]
  then
    local ENV_VARS="export $4"
  else
    local ENV_VARS=$4
  fi
  local FILENAME=deps/$MODULE-$VERSION.tar.gz
  local BUILDDIR=deps/build/$MODULE-$VERSION
  local LIBDIR=deps/$MODULE-$VERSION
  local ROOT=$PWD
  if [ ! -f "$FILENAME" ] || [ ! -d "$LIBDIR" ]
  then
    if [ ! -f "$FILENAME" ]
    then
      echo "Downloading $MODULE-$VERSION"
      get_sdl_lib_url $MODULE $VERSION "tar.gz"
      curl -o "$FILENAME" "$SDL_LIB_URL"
    fi
    echo "Building $MODULE-$VERSION"
    mkdir -p deps/build
    mkdir -p $LIBDIR
    tar -zxf "$FILENAME" -C deps/build
    cd $BUILDDIR
    ($ENV_VARS ; $CONFIGURE_PREFIX ./configure --prefix=$ROOT/$LIBDIR $CONFIGURE_OPTIONS)
    $MAKE_PREFIX make -j4
    $MAKE_PREFIX make install
    cd $ROOT
    rm -rf deps/build
  fi
  ln -sf "$ROOT/$LIBDIR" ext/SDL2
}

function install_sdl_macos {
  local MODULE=$1
  local VERSION=$2
  local FILENAME=deps/$MODULE-$VERSION.dmg
  if [ ! -f "$FILENAME" ]
  then
    get_sdl_lib_url $MODULE $VERSION "dmg"
    curl -o "$FILENAME" "$SDL_LIB_URL"
  fi
  local VOLUME=$(hdiutil attach $FILENAME | grep -o '/Volumes/.*')
  mkdir -p ~/Library/Frameworks
  echo "Installing framework:" "/Volumes/SDL2"/*.framework
  cp -rp "$VOLUME"/*.framework ~/Library/Frameworks
  if [ -d "$VOLUME/optional" ]
  then
    echo "Installing optional framework:" "/Volumes/SDL2/optional"/*.framework
    cp -rp "$VOLUME"/optional/*.framework ~/Library/Frameworks
  fi
  hdiutil detach "$VOLUME"
}

function install_sdl_android {
  local MODULE=$1
  local VERSION=$2
  local DIRNAME=deps/$MODULE-$VERSION
  local FILENAME=$DIRNAME.tar.gz
  if [ ! -f "$FILENAME" ]
  then
    get_sdl_lib_url $MODULE $VERSION "tar.gz"
    curl -o "$FILENAME" "$SDL_LIB_URL"
  fi
  tar -zxf $FILENAME -C ext/SDL2
}

function install_sdl_ios {
  local MODULE=$1
  local VERSION=$2
  local DIRNAME=deps/$MODULE-$VERSION
  local FILENAME=$DIRNAME.tar.gz
  if [ ! -f "$FILENAME" ]
  then
    get_sdl_lib_url $MODULE $VERSION "tar.gz"
    curl -o "$FILENAME" "$SDL_LIB_URL"
  fi
  tar -zxf $FILENAME -C ext/SDL2
}

function install_sdl_3ds {
  # devkitPro does not package SDL2 for 3DS, so build it from the same upstream
  # release the other targets use. The n3ds driver is CMake-only, so this cannot
  # reuse install_sdl_lib's autotools flow.
  local SDL_TARBALL=deps/SDL2-$SDL_VERSION.tar.gz
  local MIXER_TARBALL=deps/SDL2_mixer-$SDL_MIXER_VERSION.tar.gz
  if [ ! -f "$SDL_TARBALL" ]
  then
    echo "Downloading SDL2-$SDL_VERSION"
    get_sdl_lib_url "SDL2" $SDL_VERSION "tar.gz"
    curl -fsSL -o "$SDL_TARBALL" "$SDL_LIB_URL"
  fi
  if [ ! -f "$MIXER_TARBALL" ]
  then
    echo "Downloading SDL2_mixer-$SDL_MIXER_VERSION"
    get_sdl_lib_url "SDL2_mixer" $SDL_MIXER_VERSION "tar.gz"
    curl -fsSL -o "$MIXER_TARBALL" "$SDL_LIB_URL"
  fi
  # Remove the destination first: docker cp into an existing directory nests the
  # source inside it, which would silently reuse a stale patch.
  docker exec n3dsdev rm -rf /tmp/sdl2-3ds
  docker cp "$SDL_TARBALL" n3dsdev:/tmp/
  docker cp "$MIXER_TARBALL" n3dsdev:/tmp/
  docker cp ext/sdl2-3ds n3dsdev:/tmp/sdl2-3ds
  # The wide-screen patch is optional: skip it if upstream already contains the
  # change. It must not be fatal, or bumping SDL_VERSION would break the build.
  docker exec n3dsdev /bin/bash -c "
    set -e
    cd /tmp
    rm -rf SDL2-$SDL_VERSION SDL2_mixer-$SDL_MIXER_VERSION build-sdl2 build-mixer
    tar -zxf SDL2-$SDL_VERSION.tar.gz
    tar -zxf SDL2_mixer-$SDL_MIXER_VERSION.tar.gz
    cd SDL2-$SDL_VERSION
    if git apply --check /tmp/sdl2-3ds/0001-n3ds-800x240-wide-top-screen.patch 2>/dev/null
    then
      git apply /tmp/sdl2-3ds/0001-n3ds-800x240-wide-top-screen.patch
    else
      echo 'wide-screen patch does not apply (already upstream?) - skipping'
    fi
    if git apply --check /tmp/sdl2-3ds/0002-n3ds-stick-deadzone-and-vsync.patch 2>/dev/null
    then
      git apply /tmp/sdl2-3ds/0002-n3ds-stick-deadzone-and-vsync.patch
    else
      echo 'stick dead-zone/vsync patch does not apply (already upstream?) - skipping'
    fi
    if git apply --check /tmp/sdl2-3ds/0003-n3ds-bottom-window-no-focus.patch 2>/dev/null
    then
      git apply /tmp/sdl2-3ds/0003-n3ds-bottom-window-no-focus.patch
    else
      echo 'bottom-window focus patch does not apply (already upstream?) - skipping'
    fi
    if git apply --check /tmp/sdl2-3ds/0004-n3ds-initial-text-input.patch 2>/dev/null
    then
      git apply /tmp/sdl2-3ds/0004-n3ds-initial-text-input.patch
    else
      echo 'initial-text input patch does not apply (already upstream?) - skipping'
    fi
    cd /tmp
    source /opt/devkitpro/3dsvars.sh
    arm-none-eabi-cmake -S SDL2-$SDL_VERSION -B build-sdl2 -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX=\$PORTLIBS_PREFIX
    cmake --build build-sdl2 -j4
    cmake --install build-sdl2
    arm-none-eabi-cmake -S SDL2_mixer-$SDL_MIXER_VERSION -B build-mixer -DCMAKE_INSTALL_PREFIX=\$PORTLIBS_PREFIX \
      -DSDL2MIXER_VORBIS=STB -DSDL2MIXER_MP3=MINIMP3 -DSDL2MIXER_FLAC=DRFLAC \
      -DSDL2MIXER_MOD=OFF -DSDL2MIXER_OPUS=OFF -DSDL2MIXER_FLUIDSYNTH=OFF \
      -DSDL2MIXER_WAVPACK=OFF -DSDL2MIXER_MIDI=OFF
    cmake --build build-mixer -j4
    cmake --install build-mixer
  "
}

mkdir -p deps
if [ "$BUILD_TARGET" == "appimage" ] || [ "$BUILD_TARGET" == "codeql-cpp" ]
then
  sudo apt-get update && sudo apt-get -y install libgl1-mesa-dev libsdl2-dev libsdl2-mixer-dev
elif [ "$BUILD_TARGET" == "n3ds" ]
then
  install_sdl_3ds
elif [ "$BUILD_TARGET" == "flatpak" ]
then
  sudo apt-get update && sudo apt-get -y install flatpak-builder
  sudo flatpak remote-add --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
  sudo flatpak-builder repo com.github.bvschaik.julius.json --install-deps-from=flathub --install-deps-only --delete-build-dirs
  sudo rm -R .flatpak-builder
elif [ ! -z "$SDL_VERSION" ] && [ ! -z "$SDL_MIXER_VERSION" ]
then
  if [ "$BUILD_TARGET" == "mac" ]
  then
    install_sdl_macos "SDL2" $SDL_VERSION
    install_sdl_macos "SDL2_mixer" $SDL_MIXER_VERSION
  elif [ "$BUILD_TARGET" == "android" ]
  then
    install_sdl_android "SDL2" $SDL_VERSION
    install_sdl_android "SDL2_mixer" $SDL_MIXER_VERSION
  elif [ "$BUILD_TARGET" == "ios" ]
  then
    install_sdl_ios "SDL2" $SDL_VERSION
    install_sdl_ios "SDL2_mixer" $SDL_MIXER_VERSION
  else
    if [ "$BUILD_TARGET" == "emscripten" ]
    then
      source ${PWD}/emsdk/emsdk_env.sh
      CONFIGURE_PREFIX="emconfigure"
      MAKE_PREFIX="emmake"
      SDL_CONFIGURE_OPTIONS="--host=wasm32-unknown-emscripten --disable-assembly --disable-cpuinfo"
      SDL_MIXER_CONFIGURE_OPTIONS="--host=wasm32-unknown-emscripten"
    fi
    install_sdl_lib "SDL2" $SDL_VERSION "$SDL_CONFIGURE_OPTIONS"
    install_sdl_lib "SDL2_mixer" $SDL_MIXER_VERSION "$SDL_MIXER_CONFIGURE_OPTIONS" \
      "SDL2_CONFIG=$PWD/deps/SDL2-$SDL_VERSION/bin/sdl2-config"
  fi
fi
