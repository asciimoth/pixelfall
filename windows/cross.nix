{ pkgs, box2d }:
let
  inherit (pkgs) lib;
  # Keep the MinGW headers, import libraries and runtime DLLs from one
  # CLANG64 repository snapshot. Each archive is independently verified.
  package =
    line:
    let
      fields = lib.splitString "  " line;
    in
    pkgs.fetchurl {
      url = "https://repo.msys2.org/mingw/clang64/${builtins.elemAt fields 1}";
      sha256 = builtins.head fields;
    };
  packages = map package (lib.splitString "\n" (lib.trim (builtins.readFile ./clang64.sha256)));
  sysroot = pkgs.runCommand "pixelfall-clang64" { nativeBuildInputs = [ pkgs.zstd ]; } ''
    mkdir "$out"
    for pkg in ${toString packages}; do
      tar xf "$pkg" -C "$out" clang64
    done
  '';
  prefix = "${sysroot}/clang64";
in
pkgs.stdenvNoCC.mkDerivation {
  pname = "pixelfall-windows";
  version = "unstable";
  src = lib.fileset.toSource {
    root = ../.;
    fileset = lib.fileset.unions [
      ../Makefile
      ../src
      ../demos
      ../tests
      ../windows
      ../box2d-friction.patch
    ];
  };
  nativeBuildInputs = with pkgs; [
    llvmPackages.clang-unwrapped
    llvmPackages.lld
    binutils-unwrapped
    pkg-config-unwrapped
  ];
  BOX2D_SRC = box2d.src;
  LUAUTF8_SRC = pkgs.luajitPackages.luautf8.src;
  LPEG_SRC = pkgs.luajitPackages.lpeg.src;
  MINGW_PREFIX = prefix;
  PKG_CONFIG_SYSROOT_DIR = sysroot;
  PKG_CONFIG_LIBDIR = "${prefix}/lib/pkgconfig";
  WIN_CC = "clang --target=x86_64-w64-windows-gnu --sysroot=${prefix}";
  WIN_LDFLAGS = "-fuse-ld=lld -rtlib=compiler-rt -resource-dir=${prefix}/lib/clang/23";
  enableParallelBuilding = true;
  buildFlags = [ "windows" ];
  installPhase = ''
    cp -R build/windows "$out"
  '';
  dontFixup = true;
}
