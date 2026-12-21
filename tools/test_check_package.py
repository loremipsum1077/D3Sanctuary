import io
import unittest
import zipfile

from check_package import PROGRAMS, problems


def package(**changes):
    files = {"README.md": b"text", **{name: b"MZ program" for name in PROGRAMS}, **changes}
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w") as archive:
        for name, content in files.items():
            if content is not None:
                archive.writestr("D3Sanctuary-1.2.3/" + name, content)
    return zipfile.ZipFile(data)


class CheckPackage(unittest.TestCase):
    def test_good_package(self):
        self.assertEqual(problems(package(), ["README.md"]), [])

    def test_untracked_file(self):
        extra = {"build/desktop/full/d3_full_server.exe": b"MZ"}
        self.assertEqual(problems(package(**extra), ["README.md"]),
                         ["not tracked: build/desktop/full/d3_full_server.exe"])

    def test_missing_program(self):
        self.assertEqual(problems(package(**{PROGRAMS[0]: None}), ["README.md"]), ["missing: " + PROGRAMS[0]])

    def test_home_path(self):
        path = "\\".join(("C:", "Users", "someone", "build"))
        for data in (path.encode(), path.encode("utf-16-le")):
            found = problems(package(**{PROGRAMS[1]: b"MZ" + data}), ["README.md"])
            self.assertEqual(found, ["holds a home folder path: " + PROGRAMS[1]])


if __name__ == "__main__":
    unittest.main()
