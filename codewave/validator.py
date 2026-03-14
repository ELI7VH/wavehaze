import ast
from pathlib import Path


class Validator:
    """Base validator — always passes."""

    def validate(self, content: str) -> tuple[bool, str]:
        return True, ""


class GLSLValidator(Validator):
    """Structural validation matching wavehaze.c validate_glsl()."""

    def validate(self, content: str) -> tuple[bool, str]:
        if "#version" not in content:
            return False, "Missing #version directive"
        if "void main" not in content:
            return False, "Missing void main()"
        if "fragColor" not in content:
            return False, "Missing fragColor output"

        # balanced braces
        depth = 0
        for ch in content:
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth < 0:
                    return False, "Unbalanced braces: extra closing brace"
        if depth != 0:
            return False, f"Unbalanced braces: {depth} unclosed"

        return True, ""


class PythonValidator(Validator):
    """Validates Python syntax via ast.parse()."""

    def validate(self, content: str) -> tuple[bool, str]:
        try:
            ast.parse(content)
            return True, ""
        except SyntaxError as e:
            return False, f"SyntaxError line {e.lineno}: {e.msg}"


# file extension -> validator
VALIDATORS: dict[str, Validator] = {
    ".glsl": GLSLValidator(),
    ".frag": GLSLValidator(),
    ".vert": GLSLValidator(),
    ".py": PythonValidator(),
}


def get_validator(file_path: str) -> Validator:
    ext = Path(file_path).suffix.lower()
    return VALIDATORS.get(ext, Validator())
