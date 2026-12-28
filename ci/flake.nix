{
  description = "Fast-evaluating branch integration and kernel verification tooling flake";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-26.05";
  };

  outputs = { self, nixpkgs }:
    let
      supportedSystems = [ "x86_64-linux" "aarch64-linux" ];
      forAllSystems = nixpkgs.lib.genAttrs supportedSystems;
    in
    {
      checks = forAllSystems (system:
        let
          pkgs = import nixpkgs { inherit system; };
        in
        {
          integrate-tests = pkgs.runCommand "integrate-tests"
            {
              nativeBuildInputs = [
                pkgs.git
                pkgs.mypy
                pkgs.python3
                pkgs.ruff
              ];
            }
            ''
              export HOME="$TMPDIR/home"
              mkdir -p "$HOME" "$TMPDIR/ci"
              cp ${self}/integrate.py ${self}/test-integrate.sh ${self}/integrate.toml "$TMPDIR/ci/"
              chmod -R +w "$TMPDIR/ci"
              patchShebangs "$TMPDIR/ci"
              mypy --strict --cache-dir="$TMPDIR/mypy-cache" "$TMPDIR/ci/integrate.py"
              ruff check --cache-dir="$TMPDIR/ruff-cache" "$TMPDIR/ci/integrate.py"
              "$TMPDIR/ci/test-integrate.sh"
              touch "$out"
            '';
        });

      devShells = forAllSystems (system:
        let
          pkgs = import nixpkgs { inherit system; };
        in
        {
          default = pkgs.mkShell {
            packages = with pkgs; [
              b4
              bc
              bison
              cpio
              dtc
              elfutils
              flex
              git
              gmp
              gzip
              kmod
              libmpc
              mpfr
              mypy
              openssl
              pahole
              perl
              pkg-config
              python3
              qemu
              rsync
              ruff
              ubootTools
              xz
              zstd
              pkgsCross.aarch64-multiplatform.stdenv.cc
              pkgsCross.armv7l-hf-multiplatform.stdenv.cc
            ];
          };
        });
    };
}
