# Fabric Cutting Layout: Training Dataset

1000 training inputs for a **fabric cutting layout** (marker making) optimisation problem. Each input describes
one garment-like **set** of pattern pieces; a solver must place as many complete sets as possible on a 6000 x 1500 mm
fabric, rotating pieces freely but never flipping them, with at least 1 mm between any two pieces.

## Overview

| Property | Value |
|---|---|
| Files | 1000 input files, `train/set_000000.json` ... `train/set_000999.json` |
| Fabric | `L = 6000` mm, `W = 1500` mm (same in every file) |
| Piece types per file | 6 to 16 |
| Pieces per set | 9 to 40 (sum of `quantity`) |
| Shape of a piece | simple polygon, 4 to 96 vertices, millimetres |
| Total size | about 10 MB |
| Format | JSON, UTF-8 |

## Contents

```
README.md                   this file
train/
    set_000000.json         one input file = one set
    ...
    set_000999.json
```