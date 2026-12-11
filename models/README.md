# Optional models

Averunie never downloads models. Everything here is installed manually or
shipped explicitly with an offline distribution.

- `tesseract/*.traineddata` - Tesseract language data. The bundled
  `eng.traineddata` and `osd.traineddata` (orientation and script detection)
  come from the official `tesseract-ocr/tessdata_fast` repository and are
  licensed under Apache-2.0. Additional languages can be imported from the
  settings workspace or copied here.

The application reads this directory in portable mode. In a normal install it
uses the per-user model directory shown under Settings, Diagnostics.
