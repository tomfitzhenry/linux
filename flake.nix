{
  description = "Linux kernel integration tree and board verification suite";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-26.05";
  };

  outputs = { self, nixpkgs }:
    let
      ciFlake = (import ./ci/flake.nix).outputs {
        inherit nixpkgs;
        self = ./ci;
      };
      supportedSystems = [ "x86_64-linux" "aarch64-linux" ];
      forAllSystems = nixpkgs.lib.genAttrs supportedSystems;
    in
    {
      inherit (ciFlake) devShells;

      checks = forAllSystems (system:
        let
          pkgs = import nixpkgs { inherit system; };
        in
        {
          inherit (ciFlake.checks.${system}) integrate-tests;

          kernel-verify = pkgs.stdenv.mkDerivation {
            name = "linux-kernel-verify";
            src = self;
            dontUnpack = true;
            dontConfigure = true;
            dontFixup = true;

            nativeBuildInputs = with pkgs; [
              bc
              bison
              cpio
              dtc
              elfutils
              flex
              gmp
              gzip
              kmod
              libmpc
              mpfr
              openssl
              pahole
              perl
              pkg-config
              python3
              qemu
              rsync
              ubootTools
              xz
              zstd
              pkgsCross.aarch64-multiplatform.stdenv.cc
              pkgsCross.armv7l-hf-multiplatform.stdenv.cc
            ];

            buildPhase = ''
              runHook preBuild
              export BOOT_LOG_OUT="$TMPDIR/qemu-boot.log"
              bash "$src/ci/verify-kernel.sh" "$src"
              runHook postBuild
            '';

            installPhase = ''
              mkdir -p "$out"
              cp "$TMPDIR/qemu-boot.log" "$out/qemu-boot.log" 2>/dev/null || true
              touch "$out/passed"
            '';
          };
        });
    };
}
