"""Run diagnostics/test_hid_i2c.py unmodified against a fake `hid` module and
print every packet it transmits, so the native C++ implementation can be
checked byte-for-byte against the reference."""
import runpy
import sys
import types

ACTIONS = {"dp": ("0xF4", 0x00D0, 0x50), "hdmi2": ("0xF4", 0x0091, 0x50)}


def capture(action):
    writes = []
    state = {"reads": 0, "last_seq": None}

    class FakeDevice:
        def open_path(self, path):
            pass

        def write(self, report):
            writes.append(bytes(report))
            if len(writes) >= 2 and report[1] == 0x08:
                state["last_seq"] = report[2]
            return len(report)

        def read(self, size, timeout):
            state["reads"] += 1
            if state["reads"] == 1:  # handshake reply
                return list(bytes([0x0C, 0x00, 0x29, 0x00]) + b"FAKE-1.0\x00")
            return list(bytes([0x0C, state["last_seq"], 0x29, 0x00]) + b"\x00" * 10)

        def close(self):
            pass

    fake = types.ModuleType("hid")
    fake.enumerate = lambda vid, pid: [
        {"interface_number": 0, "usage_page": 0xFF00, "path": b"fake"}
    ]
    fake.device = FakeDevice
    sys.modules["hid"] = fake
    sys.argv = ["test_hid_i2c.py", action]
    import io, contextlib

    with contextlib.redirect_stdout(io.StringIO()):
        runpy.run_path("diagnostics/test_hid_i2c.py", run_name="__main__")
    return writes


if __name__ == "__main__":
    for action in ACTIONS:
        print(f"[{action}]")
        for w in capture(action):
            # report[0] is the zero report ID; strip trailing zero padding for display
            body = w[1:].rstrip(b"\x00")
            print(" ".join(f"{b:02X}" for b in w[1:]))
            print("  (non-padded:", " ".join(f"{b:02X}" for b in body), ")")
