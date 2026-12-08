# ONNX OCR model packs

Averunie never downloads models. A neural OCR pack is installed manually under
this directory (portable layout) or under the per-user model directory shown in
Settings, Diagnostics.

The ONNX provider is compiled only when ONNX Runtime is available. The runtime
is installed in `.deps/vcpkg` for development, but it is not linked into the
default build: the static runtime adds hundreds of megabytes and no licensed
model pack ships with the project, so the provider would add no capability.
Enable it explicitly with `-DAVERUNIE_ENABLE_ONNX=ON` when a model pack is
available.

## Pack layout

```
onnx/default/
    model.onnx     inference graph
    charset.txt    one token per line, in output-class order
    model.json     optional configuration
```

`charset.txt` must contain the CTC blank at the blank index, written as
`[blank]`. A token may be a single character or a short string.

`model.json` keys, all optional:

| Key | Default | Meaning |
| --- | --- | --- |
| `inputName` | `input` | graph input name |
| `outputName` | first graph output | graph output name |
| `inputWidth` | 320 | letterbox width |
| `inputHeight` | 32 | letterbox height |
| `channels` | 1 | 1 or 3 |
| `mean` | 0.5 | normalization mean |
| `stddev` | 0.5 | normalization deviation |
| `blankIndex` | 0 | CTC blank class |
| `outputMode` | `ctc` | `ctc` or `argmax` |

## Contract and limits

The pack is recognition-only: it does not detect layout. In CTC mode word
boxes are derived from the model's CTC time alignment; in argmax mode no
alignment exists and word boxes are left empty rather than invented.
Confidence is the mean softmax probability of the emitted characters.

## Licensing

Every model pack is a separate licensing decision. Do not add a pack to the
repository or a distribution without reviewing its license and recording the
source, version, and license text in `licenses/`.
