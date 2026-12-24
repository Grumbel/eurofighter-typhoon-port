# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
{
  description = "Eurofighter Typhoon (Digital Image Design, 2000) on Linux";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { self, nixpkgs }:
    let
      # The game is a 32-bit x86 binary, so only x86_64-linux makes sense here.
      system = "x86_64-linux";
      pkgs = nixpkgs.legacyPackages.${system};
      vrLibraries = [ pkgs.libuuid pkgs.libglvnd pkgs.vulkan-loader ];
    in
    {
      packages.${system} = rec {
        default = eurofighter-typhoon-wine;

        eurofighter-typhoon-wine = pkgs.writeShellApplication {
          name = "eurofighter-typhoon-wine";
          # "stable" lacks GStreamer, without which the game crashes on news videos.
          runtimeInputs = [ pkgs.wineWow64Packages.stableFull pkgs.coreutils pkgs.findutils pkgs.gnused ];
          text = builtins.readFile ./wine/eurofighter-typhoon-wine.sh;
        };

        # typhoondat (extractor), typhoonview (models), typhoonworld (terrain) and
        # typhoonfly (the start of the port)
        typhoon-tools = pkgs.stdenv.mkDerivation {
          pname = "typhoon-tools";
          version = "0.1.0";
          src = pkgs.lib.fileset.toSource {
            root = ./.;
            fileset = pkgs.lib.fileset.unions [ ./CMakeLists.txt ./src ./tests ./data ];
          };
          nativeBuildInputs = [ pkgs.cmake pkgs.pkg-config ];
          buildInputs = [ pkgs.sdl3 pkgs.libGL pkgs.openxr-loader ];
          doCheck = true;
          # The OpenXR runtime of SteamVR loads these by name and does not know
          # about the store, see src/headset.cpp
          postFixup = ''
            patchelf --add-rpath ${pkgs.lib.makeLibraryPath vrLibraries} $out/bin/typhoonfly
          '';
        };

        reset-gamma = pkgs.runCommandCC "reset-gamma" {
          buildInputs = [ pkgs.libx11 pkgs.libxxf86vm ];
          meta.mainProgram = "reset-gamma";
        } ''
          mkdir -p $out/bin
          $CC -std=c11 -O2 -Wall -Wextra -Werror -o $out/bin/reset-gamma ${./tools/reset-gamma.c} -lX11 -lXxf86vm
        '';
      };

      apps.${system} = {
        default = {
          type = "app";
          program = "${self.packages.${system}.default}/bin/eurofighter-typhoon-wine";
          meta.description = "Run Eurofighter Typhoon under Wine";
        };
        typhoondat = {
          type = "app";
          program = "${self.packages.${system}.typhoon-tools}/bin/typhoondat";
          meta.description = "List and extract the game's archives";
        };
        typhoonview = {
          type = "app";
          program = "${self.packages.${system}.typhoon-tools}/bin/typhoonview";
          meta.description = "View the game's 3D models";
        };
        typhoonworld = {
          type = "app";
          program = "${self.packages.${system}.typhoon-tools}/bin/typhoonworld";
          meta.description = "Fly over the game's terrain";
        };
        typhoonfly = {
          type = "app";
          program = "${self.packages.${system}.typhoon-tools}/bin/typhoonfly";
          meta.description = "Fly the Typhoon in the game's world";
        };
      };

      devShells.${system}.default = pkgs.mkShell {
        inputsFrom = [ self.packages.${system}.typhoon-tools ];
        # For typhoonfly --vr with SteamVR, see postFixup above
        shellHook = ''
          export LD_LIBRARY_PATH=${pkgs.lib.makeLibraryPath vrLibraries}''${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
        '';
      };

      checks.${system} = {
        inherit (self.packages.${system}) default typhoon-tools;
      };
    };
}
