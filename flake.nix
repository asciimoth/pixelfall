{
  description = "Pixelfall C17, SDL3 and Vulkan development environment";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
    git-hooks.url = "github:cachix/git-hooks.nix";
    git-hooks.inputs.nixpkgs.follows = "nixpkgs";
  };

  outputs =
    {
      self,
      nixpkgs,
      git-hooks,
      ...
    }:
    let
      eachSystem = nixpkgs.lib.genAttrs [
        "x86_64-linux"
        "aarch64-linux"
      ];
    in
    {
      packages = eachSystem (
        system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          withAutotoolsArchive = package: package.overrideAttrs { dontDisableStatic = true; };
          withMesonArchive =
            package:
            package.overrideAttrs (old: {
              mesonFlags = (old.mesonFlags or [ ]) ++ [ "-Ddefault_library=both" ];
            });
          luaArchive =
            name: module: sources:
            pkgs.stdenv.mkDerivation {
              pname = name;
              inherit (module) src version;
              nativeBuildInputs = [ pkgs.pkg-config ];
              buildInputs = [ pkgs.luajit ];
              dontConfigure = true;
              buildPhase = ''
                runHook preBuild
                $CC $(pkg-config --cflags luajit) -O2 -c ${toString sources}
                $AR rcs ${name}.a ./*.o
                runHook postBuild
              '';
              installPhase = ''
                runHook preInstall
                install -Dm644 ${name}.a "$out/lib/${name}.a"
                runHook postInstall
              '';
            };
          luautf8 = luaArchive "lua-utf8" pkgs.luajitPackages.luautf8 [ "lutf8lib.c" ];
          lpeg = luaArchive "lpeg" pkgs.luajitPackages.lpeg [
            "lpcap.c"
            "lpcode.c"
            "lpcset.c"
            "lpprint.c"
            "lptree.c"
            "lpvm.c"
          ];
          libpng = withAutotoolsArchive pkgs.libpng;
          bzip2 = pkgs.bzip2.override { enableStatic = true; };
          brotli = (pkgs.brotli.override { staticOnly = true; }).overrideAttrs (old: {
            cmakeFlags = old.cmakeFlags ++ [ "-DCMAKE_POSITION_INDEPENDENT_CODE=ON" ];
          });
          freetype = withAutotoolsArchive (pkgs.freetype.override { inherit bzip2 libpng; });
          fontconfig = (pkgs.fontconfig.override { inherit freetype expat; }).overrideAttrs (old: {
            dontDisableStatic = true;
            configureFlags = old.configureFlags ++ [ "--enable-static" ];
          });
          expat = withAutotoolsArchive pkgs.expat;
          pixman = withMesonArchive pkgs.pixman;
          pcre2 = withAutotoolsArchive pkgs.pcre2;
          libffi = withAutotoolsArchive (pkgs.libffi.override { doCheck = false; });
          glib = withMesonArchive (
            (pkgs.glib.override {
              inherit libffi pcre2;
              withIntrospection = false;
            }).overrideAttrs
              (old: {
                mesonFlags = builtins.filter (flag: !(pkgs.lib.hasPrefix "-Dsysprof=" flag)) old.mesonFlags ++ [
                  "-Dsysprof=disabled"
                  "-Dlibmount=disabled"
                  "-Dselinux=disabled"
                ];
              })
          );
          cairo = withMesonArchive (
            pkgs.cairo.override {
              inherit
                fontconfig
                freetype
                glib
                libpng
                pixman
                ;
              x11Support = false;
              xcbSupport = false;
            }
          );
          graphite2 = (pkgs.graphite2.override { static = true; }).overrideAttrs (old: {
            cmakeFlags = old.cmakeFlags ++ [ "-DCMAKE_POSITION_INDEPENDENT_CODE=ON" ];
          });
          harfbuzz = withMesonArchive (
            pkgs.harfbuzz.override {
              inherit freetype glib graphite2;
              withIntrospection = false;
            }
          );
          libdatrie = withAutotoolsArchive pkgs.libdatrie;
          libthai = withAutotoolsArchive (pkgs.libthai.override { inherit libdatrie; });
          fribidi = withMesonArchive pkgs.fribidi;
          pango = withMesonArchive (
            pkgs.pango.override {
              inherit
                cairo
                glib
                harfbuzz
                fribidi
                libthai
                ;
              x11Support = false;
              withIntrospection = false;
            }
          );
          sdl3 = pkgs.sdl3.overrideAttrs (old: {
            postPatch = old.postPatch + ''
              # Keep SDL's dlopen backends discoverable outside the build shell.
              substituteInPlace cmake/sdlchecks.cmake \
                --replace-fail 'set(''${_LNAME}_LIB_SONAME ''${_LIB_REGEXD})' \
                               'set(''${_LNAME}_LIB_SONAME ''${_LIB_LIBDIR}/''${_LIB_REGEXD})'
              substituteInPlace src/core/linux/SDL_dbus.c \
                --replace-fail '"libdbus-1.so.3"' '"${pkgs.lib.getLib pkgs.dbus}/lib/libdbus-1.so.3"'
            '';
            cmakeFlags =
              builtins.filter (flag: !(pkgs.lib.hasPrefix "-DSDL_DEPS_SHARED:" flag)) old.cmakeFlags
              ++ [
                "-DSDL_STATIC=ON"
                "-DSDL_DEPS_SHARED=ON"
              ];
          });
        in
        {
          box2d = pkgs.stdenv.mkDerivation {
            pname = "box2d";
            patches = [ ./box2d-friction.patch ];
            version = "3.2.0";
            src = pkgs.fetchzip {
              url = "https://codeload.github.com/erincatto/box2d/tar.gz/178495ba35695aefe9c321e569d2277f06db3b90";
              extension = "tar.gz";
              hash = "sha256-q+7YbDq+BUQklfduc7+Nfgy6XeAWouehfm8Ct7e++os=";
            };
            nativeBuildInputs = [ pkgs.cmake ];
            env.NIX_CFLAGS_COMPILE = "-fno-fast-math -ffp-contract=off";
            cmakeFlags = [
              "-DBOX2D_SAMPLES=OFF"
              "-DBOX2D_UNIT_TESTS=OFF"
              "-DBOX2D_DISABLE_SIMD=ON"
              "-DBOX2D_DOUBLE_PRECISION=OFF"
            ];
          };
          # Supply unmodified sources to the Debian build, without Nix's runtime paths.
          portable-sources = pkgs.linkFarm "pixelfall-portable-sources" {
            box2d = self.packages.${system}.box2d.src;
            sdl3 = pkgs.sdl3.src;
            yyjson = pkgs.yyjson.src;
            "luautf8.tar.gz" = pkgs.luajitPackages.luautf8.src;
            "lpeg.tar.gz" = pkgs.luajitPackages.lpeg.src;
          };
          windows = import ./windows/cross.nix {
            inherit pkgs;
            inherit (self.packages.${system}) box2d;
          };
          wine = pkgs.writeShellScriptBin "pixelfall-wine" ''
            # Use the packaged catalogue instead of the development shell's Linux paths.
            unset PIXELFALL_PATH
            exec ${pkgs.lib.getExe pkgs.wine64} ${self.packages.${system}.windows}/pixelfall.exe "$@"
          '';
          default = pkgs.stdenv.mkDerivation {
            pname = "pixelfall";
            version = "unstable";
            src = pkgs.lib.fileset.toSource {
              root = ./.;
              fileset = pkgs.lib.fileset.unions [
                ./Makefile
                ./windows/build.mk
                ./demos
                ./src
                ./tests
                ./experiments
                ./docs/pixelfall-probe.c
              ];
            };
            nativeBuildInputs = [ pkgs.pkg-config ];
            LUA_UTF8_LIB = "${luautf8}/lib/lua-utf8.a";
            LUA_LPEG_LIB = "${lpeg}/lib/lpeg.a";
            buildInputs = [
              self.packages.${system}.box2d
              sdl3
              pango
              fontconfig
              cairo
              (withAutotoolsArchive pkgs.enet)
              pkgs.luajit
              pkgs.yyjson
              libpng
              pkgs.vulkan-headers
              pkgs.vulkan-loader
              pkgs.zlib
              pkgs.zlib.static
              (pkgs.zstd.override { enableStatic = true; })
              brotli.lib
              pcre2
              fribidi
              libthai
              libdatrie
            ];

            FONTCONFIG_FILE = pkgs.makeFontsConf { fontDirectories = [ pkgs.dejavu_fonts ]; };
            doCheck = true;
            checkTarget = "test";
            nativeCheckInputs = with pkgs; [
              imagemagick
              xdotool
              xvfb-run
            ];
            VK_LAYER_PATH = "${pkgs.vulkan-validation-layers}/share/vulkan/explicit_layer.d";
            LAVAPIPE_ICD = "${pkgs.mesa}/share/vulkan/icd.d/lvp_icd.${pkgs.stdenv.hostPlatform.uname.processor}.json";

            installPhase = ''
              runHook preInstall
              install -Dm755 build/pixelfall "$out/bin/pixelfall"
              runHook postInstall
            '';
            meta.mainProgram = "pixelfall";
          };

          ci = self.packages.${system}.default.overrideAttrs (_: {
            pname = "pixelfall-ci";
            buildInputs = [
              self.packages.${system}.box2d
              pkgs.sdl3
              pkgs.pango
              pkgs.fontconfig
              pkgs.cairo
              pkgs.enet
              pkgs.luajit
              pkgs.yyjson
              pkgs.libpng
              pkgs.vulkan-headers
              pkgs.vulkan-loader
              pkgs.zlib
              pkgs.zstd
            ];
            LUA_UTF8_LIB = "${pkgs.luajitPackages.luautf8}/lib/lua/5.1/lua-utf8.so";
            LUA_LPEG_LIB = "${pkgs.luajitPackages.lpeg}/lib/lua/5.1/lpeg.so";
            VK_LAYER_PATH = null;
            LAVAPIPE_ICD = null;
            makeFlags = [ "VIEWER_STATIC=0" ];
            # The fast suite builds the viewer and test binaries together.
            buildFlags = [ "test-fast" ];
            enableParallelBuilding = true;
            doCheck = false;
          });
        }
      );

      checks = eachSystem (system: {
        pixelfall = self.packages.${system}.default;
        pre-commit-check = git-hooks.lib.${system}.run {
          src = ./.;
          hooks = {
            check-added-large-files.enable = true;
            check-case-conflicts.enable = true;
            check-merge-conflicts.enable = true;
            check-toml.enable = true;
            check-yaml.enable = true;
            commitizen.enable = true;
            deadnix.enable = true;
            end-of-file-fixer.enable = true;
            markdownlint = {
              enable = true;
              files = "^(README|LUA)\\.md$";
            };
            nixfmt.enable = true;
            shellcheck.enable = true;
            statix.enable = true;
            trim-trailing-whitespace.enable = true;
            typos.enable = true;
            format-sources = {
              name = "C format";
              entry = "${nixpkgs.legacyPackages.${system}.clang-tools}/bin/clang-format";
              enable = true;
              files = "^(src|tests)/.*\\.(c|h)$";
              args = [
                "--dry-run"
                "--Werror"
              ];
            };
          };
        };
      });

      devShells = eachSystem (
        system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          hook = self.checks.${system}.pre-commit-check;
          pixelfall = self.packages.${system}.default;
        in
        {
          default = pkgs.mkShell {
            inputsFrom = [ pixelfall ];
            inherit (pixelfall)
              VK_LAYER_PATH
              LAVAPIPE_ICD
              LUA_UTF8_LIB
              LUA_LPEG_LIB
              ;
            packages =
              with pkgs;
              [
                clang-tools
                cppcheck
                git
                vulkan-tools
                zip
                (mdformat.withPlugins (plugins: [ plugins.mdformat-gfm ]))
              ]
              ++ hook.enabledPackages;
            shellHook = ''
              ${hook.shellHook}
              pixelfall_root="$(git rev-parse --show-toplevel 2>/dev/null || pwd)"
              export PATH="$pixelfall_root/build:$PATH"
              if [[ ";''${PIXELFALL_PATH-}" != *";$pixelfall_root/demos" ]]; then
                export PIXELFALL_PATH="''${PIXELFALL_PATH:+$PIXELFALL_PATH;}$pixelfall_root/demos"
              fi
              unset pixelfall_root
            '';
          };
        }
      );
    };
}
