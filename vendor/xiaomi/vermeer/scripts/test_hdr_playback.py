# SPDX-License-Identifier: GPL-2.0-only
import hashlib
import json
import struct
import unittest
from unittest.mock import patch
import xml.etree.ElementTree as ET

from overlay import hdr_playback_codecs, PLAYBACK_LIBS, playback_library, os402_properties, playback_specs


BASE = b"""<MediaCodecs>
    <Include href="media_codecs_google_c2.xml" />
    <Encoders><MediaCodec name="c2.qti.hevc.encoder" type="video/hevc" /></Encoders>
</MediaCodecs>"""
DOLBY = b'<MediaCodec name="c2.qti.dv.decoder" type="video/dolby-vision" />'
HEVC = b"""<MediaCodec name="c2.qti.hevc.decoder" type="video/hevc">
    <Alias name="OMX.qcom.video.decoder.hevc" />
    <Limit name="size" min="96x96" max="8192x8192" />
</MediaCodec>"""


def manifest(entries):
    return b"<!-- vendor notice --><MediaCodecs><Decoders>" + entries + b"</Decoders></MediaCodecs>"


class HDRPlaybackTest(unittest.TestCase):
    def test_keep_stock_hdr_without_enabling_protected_composition(self):
        props = ("ro.hwui.use_vulkan=true\nro.surface_flinger.has_HDR_display=true\n"
                 "ro.surface_flinger.protected_contents=true\nro.hardware.vulkan=vendor\n"
                 "ro.hardware.egl=vendor\nro.gfx.driver.1=vendor\ngraphics.gpu.profiler.support=true\n"
                 "debug.sf.disable_client_composition_cache=0\n")
        base = props.replace("=true", "=false") + "# Vermeer 6.18 Route-B Graphics Stack\n"
        result = os402_properties(base, props).splitlines()
        self.assertIn("ro.surface_flinger.has_HDR_display=true", result)
        self.assertIn("ro.surface_flinger.protected_contents=false", result)
        with self.assertRaises(ValueError):
            os402_properties(base, props + "ro.surface_flinger.has_HDR_display=false\n")

    def test_optional_dv_preserves_encoder_config(self):
        base = {"OptionalCodecs": [], "Features": {"platform_disable_ubwc": True},
                "Presets": {"enc_linear_color_format": 3},
                "QC2CodecPlugins": ["libvermeer_qc2.so"]}
        result = playback_specs("// Kalama\n" + json.dumps({"Video": base}))
        video = json.loads(result)["Video"]
        self.assertEqual(video.pop("DolbyVision")["profiles"], [5, 8, 9])
        self.assertEqual(video["OptionalCodecs"].pop(), "c2.qti.dv.decoder")
        self.assertEqual(video, base)
        with self.assertRaises(ValueError):
            playback_specs(result)

    def test_only_ordinary_dv_changes_pipeline_flags(self):
        _, _, patches = PLAYBACK_LIBS["libqcodec2_v4l2codec.so"]
        # The first two fields in each tuple are the offset and original
        # instruction. The secure decoder's store at 0x6e45c stays untouched.
        registry = [entry for entry in patches if entry[0] < 0x70000]
        self.assertEqual(registry, [(0x6e400, 0xb90be3f5, 0xb90be3fa)])
        moves = {offset: (new >> 5) & 0xffff for offset, _, new in patches}
        self.assertEqual((moves[0x132288] << 16) | moves[0x132280], 0x7fa30c04)

    def test_decoder_branches(self):
        for name, (_, _, changes) in list(PLAYBACK_LIBS.items()):
            before = bytearray(changes[-1][0] + 8)
            after = bytearray(len(before))
            for offset, old, new in changes:
                struct.pack_into("<I", before, offset, old)
                struct.pack_into("<I", after, offset, new)
            with self.assertRaises(ValueError):
                playback_library(name, before)
            source = hashlib.sha256(before).hexdigest()
            result = hashlib.sha256(after).hexdigest()
            with patch.dict(PLAYBACK_LIBS, {name: (source, result, changes)}):
                self.assertEqual(playback_library(name, before), after)
                with self.assertRaises(ValueError):
                    playback_library(name, after)
            with patch.dict(PLAYBACK_LIBS, {name: (source, source, changes)}):
                with self.assertRaises(ValueError):
                    playback_library(name, before)

    def test_only_active_gallery_decoders(self):
        stock = manifest(HEVC + b"""
            <MediaCodec name="c2.dolby.decoder.hevc" type="video/dolby-vision" />
            <!-- <MediaCodec name="c2.qti.dv.decoder" type="video/dolby-vision" />
                 <MediaCodec name="c2.qti.dv.decoder.secure" type="video/dolby-vision" /> -->
            <MediaCodec name="c2.qti.hevc.decoder.secure" type="video/hevc" />
            <MediaCodec name="c2.qti.avc.decoder" type="video/avc" />""")
        result = hdr_playback_codecs(BASE, stock)
        self.assertTrue(result.startswith(b"<!-- vendor notice -->"))
        root = ET.fromstring(result)
        self.assertEqual(root.find("Include").get("href"), "media_codecs_google_c2.xml")
        self.assertEqual(root.find("Encoders/MediaCodec").get("name"), "c2.qti.hevc.encoder")
        dv, hevc = root.findall("Decoders/MediaCodec")
        self.assertEqual(dv.get("name"), "c2.qti.dv.decoder")
        self.assertEqual(hevc.get("name"), "c2.qti.hevc.decoder")
        self.assertEqual(hevc.find("Alias").get("name"), "OMX.qcom.video.decoder.hevc")
        self.assertEqual(hevc.find("Limit").get("max"), "8192x8192")
        with self.assertRaises(ValueError):
            hdr_playback_codecs(result, stock)

    def test_reject_incompatible_stock(self):
        for entries in (HEVC, DOLBY, HEVC + DOLBY * 2, HEVC + b"<!--" + DOLBY * 2 + b"-->",
                        HEVC + DOLBY.replace(b"video/dolby-vision", b"video/hevc"),
                        HEVC + DOLBY.replace(b"/>", b'update="true" />'),
                        DOLBY + HEVC.replace(b"<Alias", b'<Feature name="secure-playback" /><Alias')):
            with self.subTest(entries=entries), self.assertRaises(ValueError):
                hdr_playback_codecs(BASE, manifest(entries))
