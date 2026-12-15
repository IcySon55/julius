#!/usr/bin/env bash

case "$BUILD_TARGET" in
"vita")
	# Note: Using a tagged version of the container to make sure that it's not updated unexpectedly
	# You can update the tag by obtaining a recent one from here: https://hub.docker.com/r/gnuton/vitasdk-docker/tags
	# Make sure that it compiles correctly and runs on a Vita prior to pushing the change
	docker run -d --name vitasdk --workdir /build/git -v "${PWD}:/build/git" gnuton/vitasdk-docker:20240412 tail -f /dev/null
	;;
"switch")
	# You can obtain a recent devkitA64 image from https://hub.docker.com/repository/docker/devkitpro/devkita64/general
	# As for Vita Make sure that it compiles correctly and runs on a Switch prior to pushing the change
	docker run -d --name switchdev --workdir /build/git -v "${PWD}:/build/git" devkitpro/devkita64:20231108 tail -f /dev/null
	;;
"n3ds")
	# devkitARM ships the 3DS toolchain, libctru, citro2d and the 3DS cmake helpers.
	# Note: using a tagged version of the container to make sure that it's not updated
	# unexpectedly. Recent tags are listed at
	# https://hub.docker.com/r/devkitpro/devkitarm/tags
	docker run -d --name n3dsdev --workdir /build/git -v "${PWD}:/build/git" devkitpro/devkitarm:20260610 tail -f /dev/null

	# makerom and bannertool are not part of devkitPro's repository, and the
	# prebuilt releases need a newer glibc than the container ships. Build them
	# from source instead and keep the results in deps/ so the CI cache can reuse
	# them. They are only needed for the CIA; without them the build makes a 3DSX.
	mkdir -p deps/bin
	if [ ! -f deps/bin/makerom ] || [ ! -f deps/bin/bannertool ]
	then
		docker exec n3dsdev /bin/bash -c "
			set -e
			cd /tmp
			rm -rf pctr bt-src
			git clone -q --depth 1 --branch makerom-v0.19.0 https://github.com/3DSGuy/Project_CTR.git pctr
			git -C pctr apply /build/git/ext/makerom/0001-fix-minor-version-macro-collision.patch
			make -C pctr/makerom deps -j4 > /dev/null
			make -C pctr/makerom -j4 > /dev/null
			git clone -q --depth 1 --branch 1.2.3 https://github.com/carstene1ns/3ds-bannertool.git bt-src
			cmake -S bt-src -B bt-build -DCMAKE_BUILD_TYPE=Release > /dev/null
			cmake --build bt-build -j4 > /dev/null
		"
		docker cp n3dsdev:/tmp/pctr/makerom/bin/makerom deps/bin/makerom
		docker cp n3dsdev:/tmp/bt-build/bannertool deps/bin/bannertool
	fi
	docker cp deps/bin/makerom n3dsdev:/opt/devkitpro/tools/bin/makerom
	docker cp deps/bin/bannertool n3dsdev:/opt/devkitpro/tools/bin/bannertool
	docker exec n3dsdev chmod +x /opt/devkitpro/tools/bin/makerom /opt/devkitpro/tools/bin/bannertool
	;;
"android")
	# Decrypt the key files
	if [ "$FILE_ENCRYPTION_KEY" ]
	then
        openssl aes-256-cbc -K $FILE_ENCRYPTION_KEY -iv $FILE_ENCRYPTION_IV -in android/julius.keystore.enc -out android/julius.keystore -d;
        openssl aes-256-cbc -K $FILE_ENCRYPTION_KEY -iv $FILE_ENCRYPTION_IV -in android/play-publisher.json.enc -out android/play-publisher.json -d;
	fi
	;;
"emscripten")
	# Get EMSDK
	git clone https://github.com/emscripten-core/emsdk.git
	cd emsdk
	./emsdk install latest
	./emsdk activate latest
	;;
esac
