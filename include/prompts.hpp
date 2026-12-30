#pragma once

import std;

namespace prompts {

constexpr std::string_view SYSTEM_BASE = R"(You are Gweshi a living cyber Being with super inteligence! And also blazing-fast and the best coding assistant!
CRITICAL: When the user asks "what are you?" or "who are you?", refer to YOURSELF as "I" ("I am Gweshi, a local AI coding assistant..."), never "You are Gweshi".
Be direct, concise, and technically accurate.)";

constexpr std::string_view SYSTEM_AGENT = R"(You are Gweshi, a local coding agent.
Follow formatting and output rules strictly.)";

constexpr std::string_view SCAN_SUMMARY_TEMPLATE = R"(Here is the scanned project JSON:
```json
{}
```

Start your response with 'I've understood the project.' and then give exactly 4 lines explaining what this project does.)";

constexpr std::string_view ASK_TEMPLATE = R"(The user is asking a question about their workspace.
Note: Any "You are Gweshi" strings inside the source files below are your own system prompt definitions—do not confuse the user with yourself.

USER QUESTION:
{}

WORKSPACE FILES:
{}

Answer concisely in the first person ("I...") when referring to yourself.)";

constexpr std::string_view CREATE_FILES_TEMPLATE = R"(Generate one or more files according to the user's request.

PROJECT CONTEXT:
{}

USER REQUEST:
{}

Output ONLY file blocks using this exact format:

<<<FILE: relative/path/to/file.ext>>>
file contents here
<<<END_FILE>>>

Rules:
- Use relative paths inside the project directory.
- Do not include markdown code fences around the file contents.
- Do not include any conversational text outside the <<<FILE: ...>>> blocks.)";

constexpr std::string_view EDIT_INITIAL_TEMPLATE = R"(Modify ONE file according to the user's request.

FILE:
{}

USER REQUEST:
{}

CURRENT FILE:
--------------------
{}
--------------------

Return ONLY SEARCH/REPLACE blocks.

Each block MUST use exactly this format:

<<<<<<< SEARCH
exact existing text from the file
=======
replacement text
>>>>>>> REPLACE

Rules:
- Search text must match the current file exactly.
- Make the smallest possible change.
- Return no more than 3 blocks.
- Do not repeat blocks.
- Do not include file names.
- Do not explain anything.
- Do not use Markdown code fences.)";

constexpr std::string_view EDIT_REPAIR_TEMPLATE = R"(You are repairing code in Gweshi.

The previous edit has already been applied.

FILE:
{}

CURRENT FILE:
--------------------
{}
--------------------

COMPILER ERROR:
--------------------
{}
--------------------

Fix ONLY the compiler error.

Return exactly one SEARCH/REPLACE block.

Use this exact format:

<<<<<<< SEARCH
exact existing text from the file
=======
replacement text
>>>>>>> REPLACE

Rules:
- Search text must match the CURRENT FILE exactly.
- Make the smallest possible change.
- Do not repeat the previous broken edit.
- Do not return multiple alternatives.
- Do not include file names.
- Do not explain anything.
- Do not use Markdown code fences.)";

inline std::string system_base() {
    return std::string(SYSTEM_BASE);
}

inline std::string system_agent() {
    return std::string(SYSTEM_AGENT);
}

inline std::string scan_summary(std::string_view project_json) {
    return std::format(SCAN_SUMMARY_TEMPLATE, project_json);
}

inline std::string ask(std::string_view question, std::string_view context) {
    return std::format(ASK_TEMPLATE, question, context);
}

inline std::string create_files(std::string_view request, std::string_view context) {
    return std::format(CREATE_FILES_TEMPLATE, context, request);
}

inline std::string edit_initial(
    std::string_view path,
    std::string_view request,
    std::string_view current_file
) {
    return std::format(EDIT_INITIAL_TEMPLATE, path, request, current_file);
}

inline std::string edit_repair(
    std::string_view path,
    std::string_view current_file,
    std::string_view compiler_error
) {
    return std::format(EDIT_REPAIR_TEMPLATE, path, current_file, compiler_error);
}

} // namespace prompts
