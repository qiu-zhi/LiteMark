# Mermaid Support

LiteMark renders ```` ```mermaid ```` code blocks natively in the preview pane. Parsing, layout, and drawing are all implemented in Qt (QPainter), with no dependency on Mermaid.js, a browser engine, or any third-party rendering library.

This is a **subset of commonly used Mermaid syntax**, not full Mermaid compatibility.

## Usage

- Set the code block language tag to `mermaid` (case-insensitive).
- The editor still shows and highlights it as a normal code block; the preview renders it as a diagram card.
- Settings → Preview → "Show Mermaid diagram" can disable preview rendering; when disabled, the block is shown as a normal code block (exports are not affected).
- If parsing fails, the syntax is unsupported, or there is not enough valid data, it automatically falls back to a normal code block.
- Diagram colors follow the preview's light/dark theme. Rendering is fully static with no animation, which suits E-ink mode.
- When exporting to PDF / DOCX, Mermaid diagrams are rendered as images and embedded in the document.

## Supported diagram types

| Type | Keyword | Support |
| --- | --- | --- |
| Flowchart | `flowchart` / `graph` | TD / TB / BT / LR / RL directions; rectangle, rounded rectangle, capsule, circle, diamond, hexagon, subroutine, database (cylinder), and parallelogram nodes; solid, dashed, and thick edges, labeled edges, chained edges, `&` multiple nodes, self-loops; `subgraph` groups and global `direction` (a subgraph's own `direction` is ignored) |
| Sequence diagram | `sequenceDiagram` | `participant` / `actor` and `as` aliases; `->>`, `-->>`, `->`, `-->` messages and self-messages; `Note over/left of/right of`; `loop` / `alt` / `opt` / `par` / `critical` / `break` / `rect` / `box` frames |
| Class diagram | `classDiagram` / `classDiagram-v2` | `class` definitions, member attributes and methods, `direction`; inheritance, composition, aggregation, association, and dependency relationships; class boxes with title and member rows |
| State diagram | `stateDiagram` / `stateDiagram-v2` | `[*]` start/end points, transitions and labels, `state "description" as ID`, `state X { ... }`, `direction` |
| ER diagram | `erDiagram` | Entity attribute blocks and simple diagrams without attributes; `direction TD/TB/LR/RL/BT`; Crow's Foot cardinality symbols at both ends (`\|\|`, `\|o`/`o\|`, `\|{`/`}\|`, `o{`/`}o`, and a single vertical bar `\|`); solid `--` (identifying) and dashed `..` (non-identifying) relationships; relationship labels |
| Pie chart | `pie` | `title`, `"label" : value`; slices and legend (the legend always shows percentages; directives such as `showData` are ignored) |
| Gantt chart | `gantt` | `title`, `dateFormat`, `section`; tasks with `id`, `after` dependencies, `d/w/h/m` durations, `milestone`; timeline, grid, and task bars (`done` / `active` / `crit` are parsed but not specially colored) |
| Mind map | `mindmap` | Indented tree and wrapper syntax (such as `root((LiteMark))`); root capsule and rounded child boxes (wrapper symbols are only used to extract text; node shapes are not distinguished) |
| Timeline | `timeline` | `title`, `section`, periods, and multi-event entries |
| User journey | `journey` / `userJourney` | `title`, `section`, tasks, scores, and actors |
| Git graph | `gitGraph` | `commit` (including `id:`), `branch`, `checkout`, `merge` |
| Quadrant chart | `quadrantChart` | `title`, `x-axis` / `y-axis`, four quadrant labels, data points `Name: [x, y]` |
| Requirement diagram | `requirementDiagram` / `requirement` | `requirement` / `element` blocks with `id`, `text`, `risk`, `verifymethod`, and `type` fields; relationship lines and labels |
| Sankey diagram | `sankey-beta` / `sankey` | CSV-style `source,target,value`; quoted fields are supported and invalid lines are ignored |
| XY chart (bar and line) | `xychart-beta` / `xychart` | `title`, `x-axis` category array, `y-axis` range, `bar` data, and `line` data |

## Other syntax notes

- YAML front matter and `%%` comment lines are supported.
- Node/edge labels support mixed Chinese and English text; text size follows the preview font setting.
- Diagrams wider than the content area are scaled proportionally to fit.
- Style/interaction statements such as `style`, `classDef`, `class`, `linkStyle`, and `click` are ignored and do not change the default theme colors.

## Known limitations

- Layout uses a simplified layered algorithm; complex diagrams may have crossing edges or slightly overlapping labels.
- Sequence diagrams do not distinguish branch styles such as `else` and do not draw activation bars; class diagrams ignore nested classes and `note`; Gantt charts do not account for weekends or `excludes`, and do not use special colors for `crit` / `done` / `active`.
- Inner states of a composite state `state X { ... }` are flattened as ordinary states; nested borders are not drawn.
- Full Mermaid syntax and all diagram types are not supported; keywords not listed in the table above show an "Unsupported diagram type: ..." message and fall back to a code block.
- There are 46 self-test cases; run them with `LITEMARK_MERMAID_TEST=1`.
- Chen notation (rectangles for entities, diamonds for relationships, ellipses for attributes, and `1`/`N` labels) and `(min,max)` cardinality notation can be drawn directly in `flowchart` using `{ }` diamonds, `( )` ellipses, `---` unarrowed lines, and `--|1|` labels (see sections 16–18 of the [Mermaid demo](mermaid-demo-en.md)).
