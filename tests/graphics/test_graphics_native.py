"""Host proof of the PSDS graphics and audio core.

Builds tests/graphics/test_*.cpp together with the shipping modules in
<repo>/graphics (the PICA200 command processor, the vertex shader
interpreter, the texture decoders and the 32 kHz PCM voice mixer) and runs
them. The C++ binaries print one line per test and pin pass counts plus
the required behaviours: display-list command decoding with float1.7.16
uniform packing, hand-assembled shader execution (arithmetic, CMP/IFC
conditionals, LOOP with aL, CALL/return), golden texture decodes for every
shipped format including ETC1 block tables, and numeric PCM mixing with
volume, pan and pitch.
"""

import subprocess
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
MAKE = ['make', '-C', str(HERE), '-f', 'Makefile.graphics']

EXPECTED_COUNTS = {
    'command-processor-tests': 20,
    'shader-interpreter-tests': 24,
    'texture-decode-tests': 12,
    'pcm-mix-tests': 11,
}

REQUIRED_TESTS = [
    'command-header-fields-decode',
    'byte-mask-writes-merge-bytes',
    'consecutive-mode-writes-sequential-registers',
    'float-uniform-f24-packing-round-trips',
    'float24-round-trips-exactly-representable-values',
    'float-uniform-f32-mode-takes-four-words',
    'int-uniforms-unpack-bytes',
    'bool-uniforms-map-bits',
    'code-transfer-fifo-writes-words',
    'opdesc-transfer-fifo-writes-words',
    'attribute-format-registers-decode-types-and-sizes',
    'attribute-buffer-config-decodes-components-and-padding',
    'fixed-attribute-data-unpacks-like-uniforms',
    'drawarrays-records-count-offset-and-mode',
    'drawelements-records-index-info',
    'finalize-stops-command-processing',
    'write-trace-is-deterministic',
    'instruction-decode-matches-the-field-layout',
    'mov-applies-swizzle-negation-and-mask',
    'dp4-broadcasts-the-dot-product',
    'mad-combines-three-sources',
    'flr-floors-each-component',
    'mul-scales-componentwise',
    'mova-truncates-into-address-registers',
    'relative-addressing-offsets-constants',
    'relative-addressing-handles-out-of-range-offsets',
    'relative-addressing-masks-the-index-with-0x7f',
    'address-registers-are-ignored-for-input-attributes',
    'cmp-and-ifc-take-the-if-branch',
    'cmp-and-ifc-take-the-else-branch',
    'ifu-and-callu-follow-boolean-uniforms',
    'loop-counts-with-al',
    'breakc-exits-a-loop-early',
    'call-runs-region-and-returns',
    'nested-calls-return-in-order',
    'jmpu-inverts-with-num-bit-0',
    'runaway-loops-hit-the-step-budget',
    'rgba8-and-rgb8-pass-through',
    'rgb565-expands-565-components',
    'rgba5551-expands-and-splits-alpha',
    'rgba4-expands-nibbles',
    'la8-and-l8-luminance-formats',
    'a8-and-hilo8-keep-alpha-and-hilo',
    'morton8x8-layout-de-tiles-textures',
    'etc1-individual-block-golden',
    'etc1-pixel-index-mapping-golden',
    'etc1-flip-splits-rows-and-clamps',
    'etc1-differential-block-golden',
    'etc1-image-decode-in-block-raster-order',
    'pan-law-is-constant-power',
    'single-voice-centre-pan-mixes-both-channels',
    'hard-pan-routes-one-channel',
    'voices-sum-before-clamping',
    'mix-saturates-at-full-scale',
    'pitch-halves-with-linear-interpolation',
    'pitch-doubles-and-depletes-data',
    'volume-scales-voice-gain',
    'looping-wraps-in-the-loop-region',
    'voices-deactivate-at-end-of-data',
    'four-voices-with-distinct-pans',
]


class GraphicsNativeTests(unittest.TestCase):
    output = ''
    returncode = -1

    @classmethod
    def setUpClass(cls):
        build = subprocess.run(MAKE, capture_output=True, text=True)
        if build.returncode != 0:
            raise AssertionError(f'native build failed:\n{build.stdout}\n{build.stderr}')
        run = subprocess.run(MAKE + ['run'], capture_output=True, text=True)
        cls.output = run.stdout + run.stderr
        cls.returncode = run.returncode

    def test_suite_passes(self):
        self.assertEqual(self.returncode, 0, self.output)

    def test_reports_the_expected_test_counts(self):
        for binary, count in EXPECTED_COUNTS.items():
            self.assertIn(f'== {binary} ==', self.output)
            self.assertIn(f'# all {count} tests passed', self.output)

    def test_covers_the_required_behaviors(self):
        for name in REQUIRED_TESTS:
            self.assertIn(f'test {name}', self.output)

    def test_no_failures_are_reported(self):
        self.assertNotIn('FAIL ', self.output)


if __name__ == '__main__':
    unittest.main()
