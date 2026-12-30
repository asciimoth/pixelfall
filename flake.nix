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
          default = pkgs.stdenv.mkDerivation {
            pname = "pixelfall";
            version = "unstable";
            src = pkgs.lib.fileset.toSource {
              root = ./.;
              fileset = pkgs.lib.fileset.unions [
                ./Makefile
                ./demos
                ./src
                ./tests
                ./docs/pixelfall-probe.c
              ];
            };
            nativeBuildInputs = [ pkgs.pkg-config ];
            LUA_UTF8_LIB = "${pkgs.luajitPackages.luautf8}/lib/lua/${pkgs.luajit.luaversion}/lua-utf8.so";
            LUA_LPEG_LIB = "${pkgs.luajitPackages.lpeg}/lib/lua/${pkgs.luajit.luaversion}/lpeg.so";
            buildInputs = with pkgs; [
              self.packages.${system}.box2d
              sdl3
              pango
              fontconfig
              cairo
              enet
              luajit
              yyjson
              libpng
              vulkan-headers
              vulkan-loader
              zlib
              zstd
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
              cp -r build/launcher "$out/bin/"
              runHook postInstall
            '';
            meta.mainProgram = "pixelfall";
          };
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
