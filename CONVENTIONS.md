# C++ conventions

Use C++23 for Blackout.

| Construct | Convention | Example |
| --- | --- | --- |
| Namespace | Lowercase letters, no separators within a name | `blackout` |
| Class, struct, enum | PascalCase | `TitleThread`, `HUDRenderer` |
| Freestanding function with a plain, unqualified name declared directly in the global namespace | PascalCase | `::BlackoutLoad` |
| Free function in a named or anonymous namespace, including helpers with internal linkage | camelCase | `blackout::registerGuestCallback`, `findSymbol` |
| Member function, including static member functions | camelCase | `registerHook`, `getUUID` |
| Public data member, including static members and function-pointer fields | PascalCase | `ImageSHA1`, `RegisterHook` |
| Non-public instance data | `m_` followed by PascalCase | `m_ThreadID` |
| Non-public static members and internal variables with static storage | `s_` followed by PascalCase | `s_ActiveHUD` |

Reserve PascalCase function names for plain freestanding functions in the global namespace. Determine scope at the declaration, even when a call site uses an unqualified name. Constructors, destructors, operators and externally mandated entry point spellings retain their language or ABI names.


Keep acronyms fully uppercase wherever they appear in identifiers and filenames. Examples include API, ABI, UUID, ID, HUD, GPU, DXR and FSR. Namespace names retain their lowercase spelling. Preserve externally specified spellings in third-party interfaces, serialized keys and generated code.

## JSON

Use lowercase `snake_case` for project-defined JSON property names, including acronyms. For example, use `always_active` and `image_sha1`. Preserve published field names when reading existing schemas and follow the required spelling in third-party schemas.

## Organization

Design around objects with clear responsibilities and ownership. Keep invariants, resource lifetimes and cleanup with the class that owns the state. Group related types in feature subfolders. Split independently changing responsibilities into separate files.

Name C++ files after the principal type or responsibility using PascalCase and the extensions `.hpp` and `.cpp`. For example, a title thread table belongs in `src/threads/ThreadTable.hpp` and `ThreadTable.cpp`. Put declarations in the header and implementation in the source. Keep exported entry points small and delegate stateful work to the owning objects.

## Game memory layouts

Model game state with named types. Put verified game globals on their owning type, for example `Game::CurrentDifficulty` for a public field. Represent object fields with fixed-width members, 32-bit pointer fields (`bjit::Pointer32`) and explicit padding. Keep address calculations inside the layout or ABI adapter that owns them. Call sites should use the named field or accessor.

Where original symbols are missing, use a descriptive name supported by observed behavior. Leave unknown regions as padding. Record the executable revision or evidence for inferred layouts, and check field offsets and structure sizes at compile time where known.

## Game functions

Always refer to a game function by a named symbol. Give each function that code calls, replaces or looks up a descriptive name, define it once with the evidence for it, and use that name instead of a raw address or `sub_XXXXXXXX`.

## Formatting

Format project C and C++ sources with clang-format 23.1.5 and the repository’s `.clang-format`. Run `bash tools/format.sh --write` to format the working tree and `bash tools/format.sh --check` to run the same check as CI.

Separate adjacent definition blocks, including struct and class definitions, with one blank line. The shared clang-format preset enforces this spacing.

## File references in agent sessions

When an agent or session message refers to a file, folder or line, write it as a Markdown link with a path relative to the repository root, so it opens from the editor: `[Main.cpp](src/Main.cpp)`, `[Main.cpp:20](src/Main.cpp#L20)`, `[Main.cpp:20-27](src/Main.cpp#L20-L27)`, `[src/](src/)`. Do not use backticks or HTML tags in place of a link. Name a file outside the repository by its complete absolute path.

## Commits

Author commits as `contact@raony.dev`.
