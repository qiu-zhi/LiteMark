# LiteMark Mermaid Rendering Examples

This document is for preview and screenshots. It covers the 15 types of Mermaid diagrams currently supported by LiteMark, plus dedicated examples of common ER diagram notations (sections 16–18).

## 1. State diagram stateDiagram-v2

```mermaid
stateDiagram-v2
  direction LR
  [*] --> Unmodified
  Unmodified --> Modified : edit
  Modified --> Saved : save
  Saved --> Modified : edit again
  Saved --> [*] : exit
```

## 2. Flowchart flowchart

```mermaid
flowchart LR
  A([Open document]) --> B{File size}
  B -->|Small file| C[Live preview]
  B -->|Large file| D[(Virtualized layout)]
  C --> E([Export PDF / DOCX])
  D --> E
```

## 3. Sankey diagram sankey-beta

```mermaid
sankey-beta
Markdown,Preview,60
Markdown,Export,25
Markdown,Settings,15
Preview,Split,35
Preview,Minimal,25
Export,PDF,15
Export,DOCX,10
```

## 4. Pie chart pie

```mermaid
pie title LiteMark view preferences
  "Split" : 35
  "Edit" : 30
  "Preview" : 25
  "Minimal" : 10
```

## 5. Class diagram classDiagram

```mermaid
classDiagram
  direction LR
  class Document {
    +QString filePath
    +int lineCount
    +setText(text)
    +saveAs(url)
  }
  class EditorState {
    +int cursorLine
    +moveTo(line, offset)
  }
  class PreviewCache {
    +QImage frame(url)
    +clear()
  }
  Document <|-- EditorState : holds
  Document *-- PreviewCache : composes
```

## 6. Gantt chart gantt

```mermaid
gantt
  title LiteMark iteration plan
  dateFormat YYYY-MM-DD
  section Editor
    Large-file tuning :done, a1, 2024-01-01, 3d
    Virtualized layout :active, a2, after a1, 4d
  section Export
    PDF export :crit, a3, after a2, 5d
    Official release :milestone, a4, 2024-01-20, 0d
```

## 7. Requirement diagram requirementDiagram

```mermaid
requirementDiagram
  requirement perf_req {
    id: 1
    text: open a 1 GB document quickly
    risk: high
    verifymethod: test
  }
  requirement export_req {
    id: 2
    text: export to PDF and DOCX
    risk: medium
    verifymethod: inspection
  }
  element editor {
    type: application
  }
  perf_req - satisfies -> editor
  export_req - satisfies -> editor
```

## 8. XY chart xychart-beta

```mermaid
xychart-beta
  title Large-file open time (seconds)
  x-axis [10MB, 100MB, 500MB, 1GB]
  y-axis Time 0 --> 6
  bar Bars [0.77, 1.09, 3.03, 5.79]
  line Trend [0.77, 1.09, 3.03, 5.79]
```

## 9. Mind map mindmap

```mermaid
mindmap
  root((LiteMark))
    Edit
      Source editing
      Live preview
    Export
      PDF
      DOCX
    Themes
      E-ink
      Custom background
```

## 10. Timeline timeline

```mermaid
timeline
  title LiteMark roadmap
  section 2026 Q4
    First release : core editor : split preview
    Mermaid support : 15 diagram types
  section 2027 Q1
    Experience polish : in-app updates
```

## 11. User journey journey

```mermaid
journey
  title Writing a technical article
  section Writing
    Outline the article : 5 : Author
    Write the draft : 4 : Author
  section Publishing
    Export to PDF : 5 : Author
    Check the layout : 3 : Author
```

## 12. Quadrant chart quadrantChart

```mermaid
quadrantChart
  title Feature priorities
  x-axis Low cost --> High cost
  y-axis Low value --> High value
  quadrant-1 Invest
  quadrant-2 Quick wins
  quadrant-3 Later
  quadrant-4 Evaluate carefully
  Mermaid: [0.7, 0.68]
  UI languages: [0.72, 0.28]
  Outline: [0.3, 0.62]
  Templates: [0.28, 0.3]
```

## 13. ER diagram erDiagram

```mermaid
erDiagram
  DOCUMENT ||--o{ TAB : contains
  TAB ||--|| EDITOR_STATE : tracks
  DOCUMENT {
    string filePath
    int lineCount
  }
  TAB {
    string title
    bool modified
  }
  EDITOR_STATE {
    int cursorLine
    int cursorOffset
  }
```

## 14. Sequence diagram sequenceDiagram

```mermaid
sequenceDiagram
  participant U as User
  participant E as Editor
  participant P as Preview
  U->>E: Open document
  E->>P: Lay out visible lines
  P-->>U: Show preview
  U->>E: Edit content
  E->>P: Incremental re-layout
  P-->>U: Refresh in real time
  Note over U,P: Editing and preview stay aligned by line
```

## 15. Git graph gitGraph

```mermaid
gitGraph
  commit id: "init"
  branch mermaid
  commit id: "parser"
  commit id: "layout"
  checkout main
  commit id: "menus"
  merge mermaid
```

## 16. ER diagram notation 1: Crow's Foot (IE notation)

Mermaid's native `erDiagram` uses Crow's Foot (IE) notation by default. At each end of a relationship, the marks read from the entity box outward as a cardinality mark plus an optional zero circle:
- A vertical bar `|` means one, a hollow circle `o` means zero, and the three-pronged crow's foot `{` pointing at the box means many.
- `||` exactly one; `|o` or `o|` zero or one; `|{` or `}|` one or more; `o{` or `}o` zero or more (left and right forms are mirror images).
- A solid line `--` is an identifying relationship (the child entity depends on the parent); a dashed line `..` is a non-identifying relationship.

### 16.1 Eight left/right cardinality combinations (vertical layout)

```mermaid
erDiagram
  A ||--o{ B : exactly one to zero or more
  C |o--o| D : zero or one to zero or one
  E }|--|{ F : one or more to one or more
  G }o--o{ H : zero or more to zero or more
  I ||--|| J : one to one
```

### 16.2 Horizontal layout, identifying/non-identifying lines, and attribute blocks

```mermaid
erDiagram
  direction LR
  CUSTOMER ||--o{ ORDER : places
  ORDER ||--|{ LINE_ITEM : contains
  PRODUCT |o--o{ REVIEW : receives
  ORDER }|..o| DISCOUNT : uses
  CUSTOMER {
    string customer_id PK
    string name
  }
  ORDER {
    string order_id PK
    date created_at
  }
```

## 17. ER diagram notation 2: cardinality labels (`1`, `N`, `0..N`, `(0,1)`)

In UML class diagrams or simplified data modeling, cardinalities are often written directly at the ends of a line as numbers or ranges. Use Mermaid's `flowchart` (or `classDiagram`) with edge labels:

### 17.1 Number / range labels (flowchart, undirected lines)

```mermaid
flowchart LR
  C["Customer"] ---|"1"| PL{"places"}
  PL ---|"0..N"| O["Order"]
  O ---|"1"| LI{"contains"}
  LI ---|"1..N"| P["Product"]
```

### 17.2 (min, max) cardinality ranges

```mermaid
flowchart TD
  S["Student"] ---|"(0, N)"| EN{"enrolls in"}
  EN ---|"(1, N)"| K["Course"]
  T["Teacher"] ---|"(1, 1)"| TE{"teaches"}
  TE ---|"(1, N)"| K
```

## 18. ER diagram notation 3: Chen notation (classic textbook style)

Proposed by Peter Chen in 1976: **rectangles are entities, diamonds are relationships, ellipses are attributes, and lines are labeled `1` / `N` / `M`**. With `flowchart` rectangles `[ ]`, diamonds `{ }`, ellipses `([ ])`, and undirected lines, the full notation can be drawn:

### 18.1 Classic 1:N and M:N relationships (with attribute ellipses)

```mermaid
flowchart LR
  STU["Student"] --- cid(["Student ID"])
  STU --- sname(["Name"])
  STU ---|"1"| R1{"enrolls in"}
  R1 ---|"M"| CRS["Course"]
  CRS --- cname(["Course title"])
  CRS ---|"1"| R2{"teaches"}
  R2 ---|"N"| T["Teacher"]
```

### 18.2 Compact Chen sketch (entities and relationships only)

```mermaid
flowchart LR
  A["Dept"] ---|"1"| W{"employs"} ---|"N"| B["Employee"]
  B ---|"M"| P{"works on"} ---|"N"| C["Project"]
```
