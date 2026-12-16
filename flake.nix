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
          default = pkgs.stdenv.mkDerivation {
            pname = "pixelfall";
            version = "unstable";
            src = pkgs.lib.fileset.toSource {
              root = ./.;
              fileset = pkgs.lib.fileset.unions [
                ./Makefile
                ./src
                ./tests
                ./docs/pixelfall-probe.c
              ];
            };
            nativeBuildInputs = [ pkgs.pkg-config ];
            buildInputs = with pkgs; [
              sdl3
              vulkan-headers
              vulkan-loader
              zstd
            ];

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
              files = "^README\\.md$";
            };
            nixfmt.enable = true;
            shellcheck.enable = true;
            statix.enable = true;
            trim-trailing-whitespace.enable = true;
            typos.enable = true;
            format-sources = {
              name = "C and GLSL format";
              entry = "${nixpkgs.legacyPackages.${system}.clang-tools}/bin/clang-format";
              enable = true;
              files = "^(src|tests|shaders)/.*\\.(c|h|vert|frag|comp|glsl)$";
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
            inherit (pixelfall) VK_LAYER_PATH LAVAPIPE_ICD;
            packages =
              with pkgs;
              [
                clang-tools
                cppcheck
                enet
                git
                glslang
                spirv-tools
                vulkan-tools
                (mdformat.withPlugins (plugins: [ plugins.mdformat-gfm ]))
              ]
              ++ hook.enabledPackages;
            inherit (hook) shellHook;
          };
        }
      );
    };
}
