<div align="center">

<picture>
  <img alt="FangornSlicer logo" src="resources/images/FangornSlicer.png" width="15%" height="15%">
</picture>

FangornSlicer: an open source Next-Gen Slicing Software for Precision 3D Prints.  
Optimize your prints with ultra-fast slicing, intelligent support generation, and seamless printer compatibility—engineered for perfection.

Based on [OrcaSlicer](https://github.com/OrcaSlicer/OrcaSlicer).

**[Download](https://github.com/Rehvlor/FangornSlicer/releases)** · **[Report a problem](https://github.com/Rehvlor/FangornSlicer/issues/new/choose)** · **[Source code](https://github.com/Rehvlor/FangornSlicer)**

</div>

# Main features

- **[Advanced Calibration Tools](https://www.orcaslicer.com/wiki/calibration_guide)**  
  Comprehensive suite: temperature towers, flow rate, retraction & more for optimal performance.
- **[Precise Wall](https://www.orcaslicer.com/wiki/quality_settings_precision#precise-wall) and [Seam Control](https://www.orcaslicer.com/wiki/quality_settings_seam)**  
  Adjust outer wall spacing and apply scarf seams to enhance print accuracy.
- **[Sandwich Mode](https://www.orcaslicer.com/wiki/quality_settings_wall_and_surfaces#innerouterinner) and [Polyholes](https://www.orcaslicer.com/wiki/quality_settings_precision#polyholes) Support**  
  Use varied infill [patterns](https://www.orcaslicer.com/wiki/strength_settings_patterns) and accurate hole shapes for improved clarity.
- **[Overhang](https://www.orcaslicer.com/wiki/quality_settings_overhangs) and [Support Optimization](https://www.orcaslicer.com/wiki#support-settings)**  
  Modify geometry for printable overhangs with precise support placement.
- **[Granular Controls and Customization](https://www.orcaslicer.com/wiki#process-settings)**  
  Fine-tune print speed, layer height, pressure, and temperature with precision.
- **Network Printer Support**  
  Seamless integration with Klipper, PrusaLink, and OctoPrint for remote control.
- **[Mouse Ear Brims](https://www.orcaslicer.com/wiki/others_settings_brim) & [Adaptive Bed Mesh](https://www.orcaslicer.com/wiki/printer_basic_information_adaptive_bed_mesh)**  
  Automatic brims and adaptive mesh calibration ensure consistent adhesion.
- **User-Friendly Interface**  
  Intuitive drag-and-drop design with pre-made profiles for popular printers.
- **[Open-Source](https://github.com/Rehvlor/FangornSlicer)**  
  Built on OrcaSlicer and the work of its community.
- **Wide Printer Compatibility**  
  Supports a broad range of printers: Bambu Lab, Prusa, Creality, Voron, and more.
- **[Belt Printer Support](https://www.orcaslicer.com/wiki/belt_printing)**  
  Slice for belt / conveyor (infinite-Z) printers, with belt-aware supports and a tilted-bed preview. Contributed by [Joseph Robertson (@HarrierPigeon)](https://github.com/HarrierPigeon).
- **[IDEX/IQEX Parallel Printing Support](https://www.orcaslicer.com/wiki/idex_iqex_parallel_printing)**  
  Print copies or mirror images of a part on every carriage of an IDEX or IQEX printer at once, with the mode chosen per plate and nozzle clearance zones shown on the bed. Contributed by [Clifford (@cgarwood82)](https://github.com/cgarwood82).
- What FangornSlicer adds is in its [release notes](https://github.com/Rehvlor/FangornSlicer/releases), and what comes from OrcaSlicer in [OrcaSlicer's change notes](https://github.com/OrcaSlicer/OrcaSlicer/releases/).

# Wiki

The [OrcaSlicer wiki](https://www.orcaslicer.com/wiki) also applies to most of FangornSlicer. It aims to provide a detailed explanation of the slicer settings, including how to maximize their use and how to calibrate and set up your printer.

- **[Access the wiki here](https://www.orcaslicer.com/wiki)**
- **[Contribute to the wiki](https://www.orcaslicer.com/wiki/how_to_wiki)**

# Download

📥 **[Download FangornSlicer from its releases page](https://github.com/Rehvlor/FangornSlicer/releases)**

Packages are published for Windows x64, Linux (AppImage and Flatpak, x86_64 and aarch64) and macOS 12 or later (universal). The Linux and macOS packages pass the automatic tests but have not been tried in real use yet, and the macOS app is not signed by Apple; the release page says how to open it.

# How to install on Windows

1. Download the file `FangornSlicer_Windows_Installer_*.exe` from the [releases page](https://github.com/Rehvlor/FangornSlicer/releases).
2. Run it. The installer is not code signed, so Windows SmartScreen may show a warning. The `.sha256` file beside it holds the SHA-256 to check the download against.

    <details>
    <summary>Troubleshooting</summary>

  - *If you have trouble running FangornSlicer, you might need to install these runtimes from Microsoft:*
  - [Microsoft Edge WebView2 Runtime](https://go.microsoft.com/fwlink/p/?LinkId=2124703) ([details](https://aka.ms/webview2))
  - [Microsoft Visual C++ Redistributable x64](https://aka.ms/vs/17/release/vc_redist.x64.exe)
    </details>

# How to Compile

FangornSlicer builds the same way as OrcaSlicer. The steps for Windows, macOS, and Linux are on the [OrcaSlicer Wiki - How to build](https://www.orcaslicer.com/wiki/how_to_build) page; use this repository's address in place of OrcaSlicer's.

# Klipper Note

If you're running Klipper, it's recommended to add the following configuration to your `printer.cfg` file.

```gcode
# Enable object exclusion
[exclude_object]

# Enable arcs support
[gcode_arcs]
resolution: 0.1
```

# Credits

**FangornSlicer** is based on [OrcaSlicer](https://github.com/OrcaSlicer/OrcaSlicer), created by [SoftFever](https://github.com/SoftFever) and developed with its community. The sponsors and backers below support OrcaSlicer, not FangornSlicer.

## OrcaSlicer's sponsors

<table>
<tr>
<td>
<a href="https://qidi3d.com/" style="display:inline-block; border-radius:8px; background:#fff;">
  <img src="SoftFever_doc\sponsor_logos\QIDI.png" alt="QIDI" width="100" height="100">
</a>
</td>
<td>
<a href="https://bigtree-tech.com/" style="display:inline-block; border-radius:8px; background:#222;">
    <img src="SoftFever_doc\sponsor_logos\BigTreeTech.png" alt="BIGTREE TECH" width="100" height="100">
</a>
</td>
</tr>
</table>

## OrcaSlicer's backers

**Ko-fi supporters** ☕: [Backers list](https://github.com/user-attachments/files/16147016/Supporters_638561417699952499.csv)

## Some Background

Open-source slicing has always been built on a tradition of collaboration and attribution. [Slic3r](https://github.com/Slic3r/Slic3r), created by Alessandro Ranellucci and the RepRap community, laid the foundation. [PrusaSlicer](https://github.com/prusa3d/PrusaSlicer) by Prusa Research built on Slic3r and acknowledged that heritage. [Bambu Studio](https://github.com/bambulab/BambuStudio) in turn forked from PrusaSlicer, and [SuperSlicer](https://github.com/supermerill/SuperSlicer) by @supermerill extended PrusaSlicer with community-driven enhancements. Each project carried the work of its predecessors forward, crediting those who came before.

OrcaSlicer began in that same spirit, drawing from BambuStudio, PrusaSlicer, and ideas inspired by CuraSlicer and SuperSlicer. But it has since grown far beyond its origins. Through relentless innovation — introducing advanced calibration tools, precise wall and seam control, tree supports, adaptive slicing, and hundreds of other features — OrcaSlicer has become the most widely used and actively developed open-source slicer in the 3D printing community. Many of its innovations have been adopted by other slicers, making it a driving force for the entire industry.

FangornSlicer continues from OrcaSlicer, under the same license.

The OrcaSlicer logo was designed by community member [Justin Levine](https://github.com/jal-co).

# License

- **FangornSlicer** is licensed under the GNU Affero General Public License, version 3.
- The **GNU Affero General Public License**, version 3 ensures that if you use any part of this software in any way (even behind a web server), your software must be released under the same license.
- FangornSlicer includes a **pressure advance calibration pattern test** adapted from Andrew Ellis' generator, which is licensed under GNU General Public License, version 3. Ellis' generator is itself adapted from a generator developed by Sineos for Marlin, which is licensed under GNU General Public License, version 3.
- The **Bambu networking plugin** is based on non-free libraries from BambuLab. It is optional to FangornSlicer and provides extended functionalities for Bambulab printer users.
