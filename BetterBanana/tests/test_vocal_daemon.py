#!/usr/bin/env python3
"""Unit + live Carla integration tests for tools/bb-vocal-daemon."""

import importlib.machinery
import importlib.util
import json
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
DAEMON_PATH = os.path.join(ROOT, "tools", "bb-vocal-daemon")
CHAIN_PATH = os.path.join(ROOT, "tools", "bb-vocal-chain")


def load_daemon_module():
    loader = importlib.machinery.SourceFileLoader("bb_vocal_daemon_mod", DAEMON_PATH)
    spec = importlib.util.spec_from_loader("bb_vocal_daemon_mod", loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


vd = load_daemon_module()


class TestVocalDaemonUnit(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory(prefix="bb-vocal-test-")
        self._old_env = {k: os.environ.get(k) for k in ("XDG_CONFIG_HOME", "XDG_RUNTIME_DIR")}
        os.environ["XDG_CONFIG_HOME"] = os.path.join(self._tmp.name, "cfg")
        os.environ["XDG_RUNTIME_DIR"] = os.path.join(self._tmp.name, "run")
        os.makedirs(os.environ["XDG_CONFIG_HOME"], exist_ok=True)
        os.makedirs(os.environ["XDG_RUNTIME_DIR"], exist_ok=True)

    def tearDown(self) -> None:
        for k, v in self._old_env.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v
        self._tmp.cleanup()

    def test_normalize_clamps_and_preserves_trim(self) -> None:
        raw = {
            "preset": "Studio Lead",
            "input_channel": "RIGHT",
            "values": {
                "input_trim": 99.0,
                "gate": -10.0,
                "warmth": float("nan"),
                "clarity": 120.0,
                "scale": 42,
            },
        }
        st = vd.normalize_state(raw)
        self.assertEqual(st["input_channel"], "right")
        self.assertEqual(st["values"]["input_trim"], 18.0)
        self.assertEqual(st["values"]["gate"], 0.0)
        self.assertEqual(st["values"]["warmth"], 45.0)
        self.assertEqual(st["values"]["clarity"], 100.0)
        self.assertEqual(st["values"]["scale"], 24)

        # Studio Singing preset exists and input_trim + scale are preserved on recall
        self.assertIsNotNone(vd.find_preset("Studio Singing"))
        st2 = vd.apply_preset_to_state(
            {"preset": "Studio Lead", "input_channel": "right", "values": {"input_trim": -4.5, "scale": 13}},
            vd.find_preset("Crisp Pop"),
        )
        self.assertEqual(st2["preset"], "Crisp Pop")
        self.assertEqual(st2["input_channel"], "right")
        self.assertEqual(st2["values"]["input_trim"], -4.5)
        self.assertEqual(st2["values"]["scale"], 13)
        self.assertEqual(vd.match_preset_name(st2["values"]), "Crisp Pop")

    def test_custom_preset_lifecycle(self) -> None:
        presets = vd.all_presets()
        with self.assertRaises(ValueError):
            vd.save_custom_preset(presets, "Studio Lead", "nope", vd.default_state()["values"])
        with self.assertRaises(ValueError):
            vd.save_custom_preset(presets, "Custom", "nope", vd.default_state()["values"])
        with self.assertRaises(ValueError):
            vd.save_custom_preset(presets, "   ", "nope", vd.default_state()["values"])

        vals = dict(vd.default_state()["values"])
        vals["input_trim"] = 6.5
        vals["gate"] = 42.0
        vals["reverb"] = 51.0
        presets, entry = vd.save_custom_preset(presets, "Late Night Verse", "Warm verse", vals)
        self.assertFalse(entry["builtin"])
        self.assertEqual(entry["values"]["input_trim"], 0.0)
        self.assertEqual(entry["values"]["gate"], 42.0)

        reloaded = vd.all_presets()
        found = vd.find_preset("late night verse", reloaded)
        self.assertIsNotNone(found)
        self.assertEqual(found["values"]["reverb"], 51.0)

        with self.assertRaises(ValueError):
            vd.delete_custom_preset(reloaded, "Clean Dry")

        after = vd.delete_custom_preset(reloaded, "Late Night Verse")
        self.assertIsNone(vd.find_preset("Late Night Verse", after))

    def test_select_channel_ports(self) -> None:
        umc = [
            "alsa_input.usb-BEHRINGER_UMC202HD:capture_FL",
            "alsa_input.usb-BEHRINGER_UMC202HD:capture_FR",
        ]
        self.assertEqual(vd.select_channel_ports(umc, "mix"), umc)
        self.assertEqual(vd.select_channel_ports(umc, "left"), [umc[0]])
        self.assertEqual(vd.select_channel_ports(umc, "right"), [umc[1]])
        mono = ["alsa_input.usb-Blue_Yeti:capture_MONO"]
        self.assertEqual(vd.select_channel_ports(mono, "right"), mono)

    def test_offline_cli_and_wrapper_syntax(self) -> None:
        subprocess.run(["bash", "-n", CHAIN_PATH], check=True)
        p = subprocess.run([DAEMON_PATH, "--channel-offline", "right"], check=True, capture_output=True, text=True)
        rep = json.loads(p.stdout)
        self.assertEqual(rep["state"]["input_channel"], "right")

        p2 = subprocess.run(
            [DAEMON_PATH, "--set-offline", "input_trim=-3.5", "gate=52", "reverb=20"],
            check=True, capture_output=True, text=True,
        )
        rep2 = json.loads(p2.stdout)
        self.assertEqual(rep2["state"]["values"]["input_trim"], -3.5)
        self.assertEqual(rep2["state"]["values"]["gate"], 52.0)

        subprocess.run([DAEMON_PATH, "--save-preset-offline", "Test Preset", "Desc"], check=True, capture_output=True, text=True)
        p3 = subprocess.run([DAEMON_PATH, "--print-presets-json"], check=True, capture_output=True, text=True)
        names = [x["name"] for x in json.loads(p3.stdout)]
        self.assertIn("Test Preset", names)
        subprocess.run([DAEMON_PATH, "--delete-preset-offline", "Test Preset"], check=True, capture_output=True, text=True)


class TestVocalDaemonCarlaLive(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory(prefix="bb-vocal-carla-")
        self._old_env = {k: os.environ.get(k) for k in ("XDG_CONFIG_HOME", "XDG_RUNTIME_DIR", "PIPEWIRE_RUNTIME_DIR")}
        if not os.environ.get("PIPEWIRE_RUNTIME_DIR") and os.environ.get("XDG_RUNTIME_DIR"):
            os.environ["PIPEWIRE_RUNTIME_DIR"] = os.environ["XDG_RUNTIME_DIR"]
        os.environ["XDG_CONFIG_HOME"] = os.path.join(self._tmp.name, "cfg")
        os.environ["XDG_RUNTIME_DIR"] = os.path.join(self._tmp.name, "run")
        os.makedirs(os.environ["XDG_CONFIG_HOME"], exist_ok=True)
        os.makedirs(os.environ["XDG_RUNTIME_DIR"], exist_ok=True)

    def tearDown(self) -> None:
        for k, v in self._old_env.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v
        self._tmp.cleanup()

    def test_carla_13_plugins_bypass_meters_and_presets(self) -> None:
        d = vd.VocalDaemon(disable_link_watcher=True, client_name="VocalChainTest")
        d.start_engine()
        try:
            self.assertEqual(len(d.sym_maps), 13)
            # Studio Lead default has autotune=0 -> true bypass
            self.assertFalse(d.autotune_inline)
            self.assertFalse(d.bypass)

            # Turn on Auto-Tune, Gate 0 -> 100%, Trim -6..+6, Slapback 0..100
            rep = d.handle_request({"cmd": "set", "values": {
                "input_trim": -6.0, "gate": 80.0, "autotune": 85.0, "tune_speed": 20.0, "slapback": 60.0,
            }})
            self.assertTrue(rep["ok"])
            self.assertTrue(d.autotune_inline)
            self.assertTrue(d._state_dirty)
            d._flush_dirty_state()
            self.assertFalse(d._state_dirty)

            # Verify fat1#scales DSP fixes: fastmode always 0, exponential filter < 0.05 at speed=20%, dynamic bias
            at_fast = d.host.get_current_parameter_value(2, d.sym_maps[2]["fastmode"])
            at_filt = d.host.get_current_parameter_value(2, d.sym_maps[2]["filter"])
            at_bias = d.host.get_current_parameter_value(2, d.sym_maps[2]["bias"])
            self.assertEqual(at_fast, 0.0)
            self.assertLess(at_filt, 0.05)
            self.assertLess(at_bias, 0.20)

            d.handle_request({"cmd": "set", "values": {"tune_speed": 0.0}})
            self.assertEqual(d.host.get_current_parameter_value(2, d.sym_maps[2]["fastmode"]), 0.0)
            self.assertLess(d.host.get_current_parameter_value(2, d.sym_maps[2]["bias"]), 0.05)

            # Extreme 0% values (gate=0 disables gate, autotune=0 removes AT from path)
            rep0 = d.handle_request({"cmd": "set", "values": {
                "input_trim": 0.0, "gate": 0.0, "warmth": 0.0, "clarity": 0.0,
                "compression": 0.0, "deesser": 0.0, "reverb": 0.0, "slapback": 0.0, "autotune": 0.0,
            }})
            self.assertTrue(rep0["ok"])
            self.assertFalse(d.autotune_inline)

            # Dry A/B bypass toggle + live meter read (including pitch telemetry)
            b1 = d.handle_request({"cmd": "bypass", "enabled": True})
            self.assertTrue(b1["ok"])
            self.assertTrue(b1["bypass"])

            m = d.handle_request({"cmd": "meters"})
            self.assertTrue(m["ok"])
            for k in ("in_db", "gate_gr", "deess_gr", "comp_gr", "lim_gr", "out_db",
                      "pitch_err_cents", "pitch_corr_cents", "scale"):
                self.assertIn(k, m["meters"])

            b0 = d.handle_request({"cmd": "bypass", "enabled": False})
            self.assertTrue(b0["ok"])
            self.assertFalse(b0["bypass"])

            # Custom preset save + delete + save_carxp
            sp = d.handle_request({"cmd": "save_preset", "name": "Live Suite", "description": "test"})
            self.assertTrue(sp["ok"])
            self.assertEqual(sp["state"]["preset"], "Live Suite")
            dp = d.handle_request({"cmd": "delete_preset", "name": "Live Suite"})
            self.assertTrue(dp["ok"])
            sc = d.handle_request({"cmd": "save_carxp"})
            self.assertTrue(sc["ok"])
            self.assertTrue(os.path.isfile(os.path.join(vd.cfg_dir(), "vocal-chain.carxp")))
        finally:
            d.host.engine_close()


if __name__ == "__main__":
    unittest.main(verbosity=2)
