# ChatGPT Model Generator (experimental)

OT3D can use a selected 2D level as visual reference for a new, editable
Animation:Master spline/patch model. The panel is optional: OT3D starts and
works normally without a network connection, account or API key.

## Workflow

1. Select a drawing level (raster, Toonz raster, vector or retained SVG).
   Open **Windows > ChatGPT Model Generator**.
2. Choose **Current drawing** or **Level sequence (up to 8 drawings)**.
   Click **Capture Selected Level**. For a longer level, the panel samples
   eight drawings across the entire sequence, including the endpoints.
   Review the thumbnails. Capture again after changing the source.
3. Edit the example prompt. Describe the desired 3D shape, reference views,
   depth, surfaces, colors and any details to simplify. The default
   limit is 200 native patches; choose a smaller limit for a simpler form.
   The current generation limit is 500 patches and 5000 CP occurrences.
4. Choose one of the following workflows.

### API (automated)

- Use a vision-capable OpenAI API model; the editable starting value is
  gpt-6.2-sol. Change it if another compatible model is available to your
  API account.
- Leave **API key file** blank to use the local OPENAI_API_KEY environment
  variable, or browse to/enter the path of an api_key.txt containing only
  your own API key. The key is read at request time. It is not shipped with
  OT3D, written to generated files, logged or stored in preferences; only
  the successfully read file's path is remembered.
- Click **Generate via API**. Confirm the external upload of the captured
  images and prompt. The OpenAI Responses API request uses HTTPS, disables
  redirects and requests store: false. The user remains responsible for
  permission to send the reference artwork and for API usage charges.
- The asynchronous request can be canceled; cancellation cannot guarantee
  the provider did not already process/bill the request. A ten-minute
  timeout and a bounded response protect the local application.

ChatGPT web subscriptions and the OpenAI API have separate billing. There
is no embedded consumer-account login or automated web-session scraping.
See [OpenAI API vision input](https://developers.openai.com/api/docs/guides/images-vision)
and [API billing](https://help.openai.com/en/articles/9039756-managing-billing-for-chatgpt-and-the-api-platform).

### ChatGPT web (no API key required in OT3D)

Click **Export & Open ChatGPT**, then choose a folder for the reference
bundle. OT3D exports only the captured PNGs and combined prompt.txt;
it opens the bundle folder and ChatGPT in the external browser.
Sign in if needed, manually attach the PNGs in their numbered order and
paste the prompt. Save the returned complete model text as an MDL
(or TXT), and click **Import Model…**. The availability and limits
of the free web plan are determined by ChatGPT. No automatic upload or
download from the browser is performed.

## Result and validation

Both routes use the same bounded, geometry-only 19.5 MDL validator.
The generation prompt demonstrates genuine position-bearing CPs, unique
attached CP occurrences, peaked and smooth spline flags, a patch table
and named color groups. The result must contain one native model, actual
shared spline edges around every explicit 3- or 4-corner patch, valid CP
and group references, no duplicate faces, and a renderable surface for
each patch. Unsupported tags, scripts, image references, external assets,
rigging, invalid topology, and over-budget results are rejected rather
than written. A plain MDL file or a single fenced MDL response is accepted;
other prose or alternate formats are not. Generated shapes are approximations,
not guaranteed exact reconstructions or verified A:M-native saves.

The resulting file is atomically published under the active installation
library's 3d/models (normally stuff/library/3d/models), with a sanitized
filename and unique suffix. Existing files are not overwritten.
The **3D Library > Models** section lists MDL files in that directory.
It can load a selected model on demand.

**Load into a new Xsheet column after saving** is enabled by default.
A successful result is exposed at the captured scene row (row 1 if editing
the level rather than the scene), in a new column at the end of the top-level
Xsheet via the normal level-load/undo workflow. If the scene or Xsheet
changes during generation, the model is still saved, but automatic insertion
is skipped. **Load Saved Model into Xsheet** explicitly inserts the saved
model into the current top-level Xsheet. The source level is left intact.
The same explicit loading option is available on browser/manual imports.

## Reference limitations

Captures are flat images of the selected level's drawings, not the
composited scene or rendered 3D models. They are bounded to 1024 pixels
per side and composited on white. Vector drawings use the existing software
reference-art renderer (average palette colors and approximate stroke
styles); each is fitted to its own drawing bounds. Raster levels retain
their pixel aspect ratio. A sequence is reference material for a single
static model, not an animation or rig. For accurate depth, provide
front/side/three-quarter drawings or a model sheet.

## Test checklist

- Local standalone A:M regression: build the amgeneratedmodel_test
  target from toonz/sources/am, then run it. It checks the actual prompt
  fixture, a multi-patch curved surface, explicit patch budget, fenced/raw
  response normalization, invalid attachment and patch topology, missing
  patches, invalid group CP reference and forbidden external resource tags.
- In a Windows build, open a scene with full-color, TLV, vector and SVG
  drawings; capture the current drawing in each and inspect orientation,
  color and white background. Capture a level of >8 drawings; verify the
  first/last and six evenly spaced drawings are displayed.
- With no key, export a reference bundle and manually import a valid
  model returned by ChatGPT. Verify the file is in Models, a new
  native A:M level/column is exposed, source cells remain untouched,
  undo removes the exposure and scene save/reopen retains the model path.
  Test the same import twice (separate files; no overwrite).
- Try incorrect credentials, quota error, cancellation, scene switch,
  inaccessible library folder, malformed output and excessive patch count.
  Verify no invalid MDL is published and no unintended column appears.
- With a valid API key, generate a simple low-density pipe or rounded
  object from a model sheet; compare its shape and CP count to the
  returned file, open it in Animation:Master 19.5, and resave/reopen.
  Test a second multi-view subject before treating this as production-ready.

The live paid API, full application runtime, and Animation:Master host
round trip require a Windows/credentialed test environment.

## Isolate a generation or Xsheet failure

With a patch budget of at least 4, use **Test with 4-Patch Pipe (Offline)**.
This writes a unique library copy of [the test pipe](samples/OT3D-Test-Pipe.mdl)
and respects the Xsheet checkbox. No input drawing, key or network is needed.
Expect 4 patches and 16 CP occurrences in two closed rings and four connecting
splines. Rotate the purple pipe to see both open ends.

1. With automatic insertion off, run the test and check the saved path.
2. Click **Load Saved Model into Xsheet** to load those same bytes.
3. Enable automatic insertion and run the test again. A second copy should
   appear in its own column. Success requires the expected A:M level in the
   target cell. Undo the exposures if desired. Library copies remain on disk.
4. Set the patch budget to 3 and run the test. Expect rejection before saving
   or exposure. Restore your normal budget afterward.

The generator accepts zero-based CP numbering supported by the native reader.
It expands short flags 0/1/4/5 to 262144/262145/262148/262149 and rejects
other unsupported flag values with a line and CP identifier. For a rejected
API model use **Save Rejected API Text** before the next completed generation
or closing the panel. This saves the returned text to a new TXT file for
inspection. Correct it and use **Import Model** to retry locally.
