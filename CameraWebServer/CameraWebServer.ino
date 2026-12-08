/*
  SmartShelf XIAO ESP32-S3 Sense: On-demand FOMO camera

  Browser: http://<ip>/   (press Detect once to capture and evaluate an image)
  - One capture per inference, no concurrent MJPEG camera task.
  - Camera frame and bounding boxes are associated via sequence ID.
  - No automatic capture or inference on page load.

  Requires an installed Edge Impulse Arduino export named
    SmartShelf_inferencing
  and ESP32 Arduino core with esp_camera, WebServer.

  Create secrets.h in this folder using the example in README.md.
  Do not commit Wi-Fi credentials to GitHub.
*/

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include "esp_camera.h"
#include "esp_jpeg_dec.h"
#include "esp_heap_caps.h"
#include <SmartShelf_inferencing.h>
#include "edge-impulse-sdk/dsp/image/image.hpp"

#include "secrets.h"

#if !defined(EI_CLASSIFIER_SENSOR) || EI_CLASSIFIER_SENSOR != EI_CLASSIFIER_SENSOR_CAMERA
#error "Please install an Edge Impulse camera model."
#endif
#if EI_CLASSIFIER_OBJECT_DETECTION_LAST_LAYER != EI_CLASSIFIER_LAST_LAYER_FOMO
#error "This browser overlay sketch expects a FOMO model."
#endif

// Seeed Studio XIAO ESP32-S3 Sense camera pins (NOT DFRobot DFR1154 pins).
static constexpr int PIN_XCLK  = 10;
static constexpr int PIN_SIOD  = 40;
static constexpr int PIN_SIOC  = 39;
static constexpr int PIN_D0    = 15;
static constexpr int PIN_D1    = 17;
static constexpr int PIN_D2    = 18;
static constexpr int PIN_D3    = 16;
static constexpr int PIN_D4    = 14;
static constexpr int PIN_D5    = 12;
static constexpr int PIN_D6    = 11;
static constexpr int PIN_D7    = 48;
static constexpr int PIN_VSYNC = 38;
static constexpr int PIN_HREF  = 47;
static constexpr int PIN_PCLK  = 13;

static constexpr float MIN_CONFIDENCE = EI_CLASSIFIER_OBJECT_DETECTION_THRESHOLD;
static constexpr size_t MAX_CACHED_JPEG = 96 * 1024;

// Temporary diagnostics for the inference heap corruption. Disable after
// successful repeated captures; scanning all PSRAM slows each frame down.
static constexpr bool HEAP_DIAGNOSTICS = false;

static void checkHeap(const char *stage) {
  if (!HEAP_DIAGNOSTICS) return;
  Serial.printf("[DEBUG-fomo-heap] checking %s\n", stage);
  if (!heap_caps_check_integrity_all(true)) {
    Serial.printf("[DEBUG-fomo-heap] CORRUPTED at %s\n", stage);
    Serial.flush();
    // Do not allocate or free more memory after detecting heap corruption.
    abort();
  }
  Serial.printf("[DEBUG-fomo-heap] OK %s\n", stage);
}

WebServer server(80);
static uint8_t *cachedJpeg = nullptr;
static size_t cachedJpegSize = 0;
static uint32_t frameSeq = 0;
static uint8_t *classifierRgb = nullptr;  // Only valid during run_classifier().
static bool cameraReady = false;

static int getImageData(size_t offset, size_t length, float *outPtr) {
  const size_t nPixels = (size_t)EI_CLASSIFIER_INPUT_WIDTH * EI_CLASSIFIER_INPUT_HEIGHT;
  if (!classifierRgb || offset > nPixels || length > nPixels - offset) return -1;
  for (size_t i = 0; i < length; i++) {
    size_t j = (offset + i) * 3;
    outPtr[i] = (uint32_t(classifierRgb[j]) << 16) |
                (uint32_t(classifierRgb[j + 1]) << 8) |
                 uint32_t(classifierRgb[j + 2]);
  }
  return 0;
}

static String jsonEscape(const char *p) {
  String s;
  if (!p) return s;
  while (*p) {
    char c = *p++;
    if (c == '\\' || c == '"') s += '\\';
    if (c == '\n' || c == '\r') continue;
    s += c;
  }
  return s;
}

static String errorJson(const String &message) {
  return String("{\"error\":\"") + jsonEscape(message.c_str()) +
         "\",\"seq\":" + String(frameSeq) + "}";
}

static bool initCamera() {
  camera_config_t cfg = {};
  cfg.ledc_channel = LEDC_CHANNEL_0;
  cfg.ledc_timer = LEDC_TIMER_0;
  cfg.pin_d0 = PIN_D0;
  cfg.pin_d1 = PIN_D1;
  cfg.pin_d2 = PIN_D2;
  cfg.pin_d3 = PIN_D3;
  cfg.pin_d4 = PIN_D4;
  cfg.pin_d5 = PIN_D5;
  cfg.pin_d6 = PIN_D6;
  cfg.pin_d7 = PIN_D7;
  cfg.pin_xclk = PIN_XCLK;
  cfg.pin_pclk = PIN_PCLK;
  cfg.pin_vsync = PIN_VSYNC;
  cfg.pin_href = PIN_HREF;
  cfg.pin_sccb_sda = PIN_SIOD;
  cfg.pin_sccb_scl = PIN_SIOC;
  cfg.pin_pwdn = -1;
  cfg.pin_reset = -1;
  cfg.xclk_freq_hz = 20000000;
  cfg.pixel_format = PIXFORMAT_JPEG;
  cfg.frame_size = FRAMESIZE_240X240; // Square: FOMO coords align with view.
  cfg.jpeg_quality = 20;              // Match the dataset collector.
  cfg.fb_count = 1;                   // Avoid two camera owners/buffers.
  cfg.fb_location = CAMERA_FB_IN_PSRAM;
  cfg.grab_mode = CAMERA_GRAB_WHEN_EMPTY;

  esp_err_t e = esp_camera_init(&cfg);
  if (e != ESP_OK) {
    Serial.printf("Camera init failed: 0x%x\n", (unsigned)e);
    return false;
  }
  return true;
}

static bool decodeFrame(const camera_fb_t &frame, uint8_t *rgb, size_t rgbBytes) {
  jpeg_dec_handle_t decoder;
  jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();
  if (jpeg_dec_open(&config, &decoder) != JPEG_ERR_OK) return false;

  jpeg_dec_header_info_t header = {};
  jpeg_dec_io_t io = {};
  io.inbuf = frame.buf;
  io.inbuf_len = static_cast<int>(frame.len);
  io.outbuf = rgb;
  int outputSize = 0;
  const bool decoded = jpeg_dec_parse_header(decoder, &io, &header) == JPEG_ERR_OK &&
      header.width == frame.width && header.height == frame.height &&
      jpeg_dec_get_outbuf_len(decoder, &outputSize) == JPEG_ERR_OK &&
      outputSize == static_cast<int>(rgbBytes) && jpeg_dec_process(decoder, &io) == JPEG_ERR_OK;
  jpeg_dec_close(decoder);
  return decoded;
}

// Capture once, store the matching JPEG for the browser, decode to RGB888,
// resize into the neural-network input, and run FOMO.
// Only this function ever accesses esp_camera_fb_get().
static bool detectFrame(String &reply) {
  if (!cameraReady || !cachedJpeg) {
    reply = errorJson("Camera or JPEG cache is not ready");
    return false;
  }

  checkHeap("before camera capture");
  // The single queued frame may have been captured before Detect once was pressed.
  camera_fb_t *fb = esp_camera_fb_get();
  if (fb) {
    esp_camera_fb_return(fb);
    fb = esp_camera_fb_get();
  }
  if (!fb) {
    reply = errorJson("Camera frame capture failed");
    return false;
  }
  checkHeap("after camera capture");

  const size_t srcW = fb->width;
  const size_t srcH = fb->height;
  const size_t jpegBytes = fb->len;
  if (fb->format != PIXFORMAT_JPEG || srcW == 0 || srcH == 0 ||
      srcW > 1024 || srcH > 1024 || jpegBytes == 0 || jpegBytes > MAX_CACHED_JPEG) {
    esp_camera_fb_return(fb);
    reply = errorJson("Unexpected camera frame/size, or JPEG exceeded cache");
    return false;
  }

  // Save the *same frame* the classifier will see. This is what /frame serves.
  memcpy(cachedJpeg, fb->buf, jpegBytes);
  cachedJpegSize = jpegBytes;
  ++frameSeq;

  const size_t srcBytes = srcW * srcH * 3;
  uint8_t *rgb = static_cast<uint8_t *>(
      heap_caps_aligned_alloc(16, srcBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!rgb) {
    esp_camera_fb_return(fb);
    reply = errorJson("Not enough PSRAM for JPEG decoding");
    return false;
  }

  const bool decoded = decodeFrame(*fb, rgb, srcBytes);
  checkHeap("after JPEG decoding, before returning frame");
  esp_camera_fb_return(fb); // Never free fb->buf yourself.
  if (!decoded) {
    free(rgb);
    reply = errorJson("JPEG to RGB888 conversion failed");
    return false;
  }

  const size_t modelW = EI_CLASSIFIER_INPUT_WIDTH;
  const size_t modelH = EI_CLASSIFIER_INPUT_HEIGHT;
  uint8_t *resized = rgb;
  if (modelW != srcW || modelH != srcH) {
    // The SDK first writes the source-sized crop into the destination,
    // then resizes it in place. Model-sized storage alone overflows here.
    const size_t modelBytes = modelW * modelH * 3;
    const size_t resizeBytes = srcBytes > modelBytes ? srcBytes : modelBytes;
    resized = (uint8_t *)heap_caps_malloc(resizeBytes,
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!resized) {
      free(rgb);
      reply = errorJson("Not enough PSRAM for model image");
      return false;
    }
    int resizeResult = ei::image::processing::crop_and_interpolate_rgb888(
        rgb, srcW, srcH, resized, modelW, modelH);
    checkHeap("after resizing, before freeing source image");
    free(rgb);
    if (resizeResult != 0) {
      free(resized);
      reply = errorJson(String("Image resize failed: ") + resizeResult);
      return false;
    }
  }

  classifierRgb = resized;
  ei::signal_t signal;
  signal.total_length = modelW * modelH;
  signal.get_data = &getImageData;
  ei_impulse_result_t result = {};
  Serial.printf("[FOMO] frame=%lu %ux%u -> %ux%u, free PSRAM %u\n",
                (unsigned long)frameSeq, (unsigned)srcW, (unsigned)srcH,
                (unsigned)modelW, (unsigned)modelH,
                (unsigned)ESP.getFreePsram());
  checkHeap("before run_classifier");
  EI_IMPULSE_ERROR e = run_classifier(&signal, &result, false);
  checkHeap("after run_classifier, before freeing model image");
  classifierRgb = nullptr;
  free(resized);
  checkHeap("after freeing model image");

  if (e != EI_IMPULSE_OK) {
    Serial.printf("[FOMO] run_classifier failed: %d\n", (int)e);
    reply = errorJson(String("Classifier error ") + (int)e +
                      ". Check tensor arena and PSRAM.");
    return false;
  }

  // JSON coordinates are in *model* image pixel space, not sensor pixels.
  reply = String("{\"seq\":") + String(frameSeq) +
          ",\"frame_w\":" + String(srcW) +
          ",\"frame_h\":" + String(srcH) +
          ",\"model_w\":" + String(modelW) +
          ",\"model_h\":" + String(modelH) +
          ",\"dsp_ms\":" + String(result.timing.dsp) +
          ",\"inference_ms\":" + String(result.timing.classification) +
          ",\"detections\":[";
  bool first = true;
  for (size_t i = 0; i < result.bounding_boxes_count; ++i) {
    auto b = result.bounding_boxes[i];
    if (!b.label || b.value < MIN_CONFIDENCE) continue;
    if (!first) reply += ',';
    first = false;
    reply += String("{\"label\":\"") + jsonEscape(b.label) +
             "\",\"confidence\":" + String(b.value, 4) +
             ",\"x\":" + String(b.x) +
             ",\"y\":" + String(b.y) +
             ",\"width\":" + String(b.width) +
             ",\"height\":" + String(b.height) + "}";
    Serial.printf("  %s %.1f%% at (%u,%u) %ux%u\n", b.label, b.value * 100.0f,
                  (unsigned)b.x, (unsigned)b.y,
                  (unsigned)b.width, (unsigned)b.height);
  }
  reply += "]}";
  if (first) Serial.println("[FOMO] no detections above threshold");
  return true;
}

// HTML draws the *JPEG matching the inference* and adds boxes on a canvas.
// Each button press requests one inference: no polling or MJPEG handler.
static const char PAGE[] PROGMEM = R"HTML(
<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>SmartShelf · Grocery detection</title>
<style>
:root{font-family:system-ui,-apple-system,Segoe UI,sans-serif;color-scheme:dark}
*{box-sizing:border-box}body{margin:0;background:#111827;color:#eef2ff}
main{max-width:970px;margin:30px auto;padding:0 16px}
header{display:flex;align-items:center;justify-content:space-between;gap:14px;flex-wrap:wrap}
h1{font-size:1.48rem;margin:0}.sub{color:#9ca3af;margin:7px 0 20px}
.panel{background:#1f2937;border:1px solid #374151;border-radius:14px;padding:16px}
.viewer{display:grid;grid-template-columns:minmax(0,1.45fr) minmax(230px,1fr);gap:16px}
@media(max-width:700px){.viewer{grid-template-columns:1fr}}
canvas{display:block;width:100%;max-width:100%;aspect-ratio:1;border-radius:10px;background:#030712}
.controls{display:flex;gap:10px;flex-wrap:wrap;margin:15px 0}
button{border:0;border-radius:9px;padding:11px 17px;background:#2563eb;color:#fff;
font-weight:700;cursor:pointer}button:disabled{opacity:.5;cursor:default}
.status{color:#b6c5dc;margin:0 0 14px}.tiny{font-size:.8rem;color:#9ca3af}
#results{list-style:none;padding:0;margin:0}#results li{display:flex;justify-content:space-between;
margin-top:9px;padding:10px 12px;background:#111827;border-radius:7px}
#results .empty{color:#9ca3af}code{color:#bcd0ff}
</style></head><body><main>
<header><h1>SmartShelf · Grocery detection</h1><span class="tiny">XIAO ESP32-S3 Sense · Edge Impulse FOMO</span></header>
<p class="sub">Press Detect once to capture one image and evaluate it. The image and detections remain visible until your next capture.</p>
<div class="viewer">
  <section class="panel"><canvas id="view" width="240" height="240"></canvas>
  <div class="controls"><button id="once" onclick="detectOnce()">Detect once</button></div>
  <p class="status" id="status">Ready · press Detect once to capture an image.</p>
  <p class="tiny" id="metrics">Waiting for first image.</p></section>
  <aside class="panel"><h3 style="margin-top:0">Detected products</h3>
  <ul id="results"><li class="empty">None yet</li></ul>
  <p class="tiny">Boxes show where the model detects a product; the labels depend on the classes in your trained model.</p>
  </aside>
</div></main>
<script>
const canvas=document.getElementById('view'),cx=canvas.getContext('2d');
const statusEl=document.getElementById('status'),metricsEl=document.getElementById('metrics');
const resultsEl=document.getElementById('results');
const detectButton=document.getElementById('once');
let busy=false;
function status(t){statusEl.textContent=t}
async function renderFrame(jpg,meta){
 const bitmap=await createImageBitmap(jpg);
 canvas.width=bitmap.width;canvas.height=bitmap.height;
 cx.drawImage(bitmap,0,0);bitmap.close();
 const W=canvas.width,H=canvas.height,mw=meta.model_w||W,mh=meta.model_h||H;
 // Center-crop transform matches Edge Impulse crop_and_interpolate_rgb888.
 const targetAspect=mw/mh;let cropX=0,cropY=0,cropW=W,cropH=H;
 if (W/H>targetAspect){cropW=H*targetAspect;cropX=(W-cropW)/2}
 else {cropH=W/targetAspect;cropY=(H-cropH)/2}
 cx.textBaseline='top';cx.font='bold 13px system-ui';cx.lineWidth=2;
 for (const b of (meta.detections||[])) {
   const x=cropX+b.x*cropW/mw,y=cropY+b.y*cropH/mh;
   const bw=Math.max(0,b.width*cropW/mw),bh=Math.max(0,b.height*cropH/mh);
   cx.strokeStyle='#4ade80';cx.fillStyle='#4ade80';
   if(bw>0&&bh>0)cx.strokeRect(x,y,bw,bh);
   else {cx.beginPath();cx.arc(x,y,5,0,2*Math.PI);cx.stroke()}
   const label=b.label+' '+Math.round(b.confidence*100)+'%';
   const labelW=Math.min(W,cx.measureText(label).width+10);
   const labelX=Math.max(0,Math.min(W-labelW,x)),labelY=Math.max(0,Math.min(H-21,y>=21?y-21:y+bh));
   cx.fillRect(labelX,labelY,labelW,20);cx.fillStyle='#052e16';cx.fillText(label,labelX+5,labelY+2);
 }
}
async function detectOnce(){
 if(busy)return;busy=true;detectButton.disabled=true;
 status('Capturing and running FOMO...');
 try {
  const t0=performance.now();
  const r=await fetch('/detect',{cache:'no-store'}),meta=await r.json();
  if(!r.ok)throw Error(meta.error||'Inference failed');
  if(meta.seq){
   const fr=await fetch('/frame?seq='+meta.seq,{cache:'no-store'});
   if(fr.status===409){status('Another viewer captured a frame. Please retry.');return}
   if(!fr.ok)throw Error('Could not load camera frame');
   await renderFrame(await fr.blob(),meta);
  }
  const elapsed=performance.now()-t0;
  metricsEl.textContent='Frame #'+meta.seq+' · '+meta.frame_w+'×'+meta.frame_h+
    ' · inference '+meta.inference_ms+' ms · total '+Math.round(elapsed)+' ms';
  status('Image captured · '+(meta.detections||[]).length+' detections');
  resultsEl.replaceChildren();
  const boxes=meta.detections||[];
  if(!boxes.length){const li=document.createElement('li');li.className='empty';li.textContent='No products above threshold';resultsEl.appendChild(li)}
  for(const b of boxes){const li=document.createElement('li');const left=document.createElement('span');
   const right=document.createElement('strong');left.textContent=b.label;right.textContent=Math.round(b.confidence*100)+'%';
   li.append(left,right);resultsEl.appendChild(li)}
 } catch(e){status('Error: '+e.message)}
 finally{busy=false;detectButton.disabled=false}
}
</script></body></html>
)HTML";

static void setupWebHandlers() {
  server.on("/", HTTP_GET, []() {
    server.sendHeader("Cache-Control", "no-store");
    server.send_P(200, "text/html", PAGE);
  });

  server.on("/detect", HTTP_GET, []() {
    String json;
    bool ok = detectFrame(json);
    server.sendHeader("Cache-Control", "no-store");
    server.send(ok ? 200 : 500, "application/json", json);
  });

  server.on("/frame", HTTP_GET, []() {
    if (!cachedJpegSize) {
      server.send(404, "text/plain", "No frame captured yet");
      return;
    }
    if (server.hasArg("seq") && server.arg("seq").toInt() != (long)frameSeq) {
      server.send(409, "text/plain", "A newer frame replaced this one");
      return;
    }
    server.sendHeader("Cache-Control", "no-store");
    server.setContentLength(cachedJpegSize);
    server.send(200, "image/jpeg", "");
    // Stream raw JPEG bytes; never convert to a String (JPEG contains NUL bytes).
    size_t offset=0;
    while (offset < cachedJpegSize && server.client().connected()) {
      size_t n = cachedJpegSize - offset;
      if (n > 1400) n = 1400;
      size_t written = server.client().write(cachedJpeg + offset, n);
      if (written == 0) break;
      offset += written;
      delay(0);
    }
  });
  server.onNotFound([]() {server.send(404,"text/plain","Not found");});
}

// Use this instead of the original app_httpd.cpp startCameraServer():
// this server owns port 80 and serves camera images with FOMO overlays.
static void startDetectionServer() {
  setupWebHandlers();
  server.begin();
  Serial.print("Camera Ready! Use 'http://");
  Serial.print(WiFi.localIP());
  Serial.println("' and press Detect once");
}

void setup() {
  Serial.begin(115200);
  delay(1200);
  Serial.println("\nSmartShelf XIAO ESP32-S3 · On-demand FOMO");
  Serial.printf("Model input: %d x %d, FOMO=%d\n",
                EI_CLASSIFIER_INPUT_WIDTH, EI_CLASSIFIER_INPUT_HEIGHT,
                EI_CLASSIFIER_OBJECT_DETECTION);
  Serial.printf("PSRAM: %s; available %u bytes\n", psramFound()?"YES":"NO",
                (unsigned)ESP.getFreePsram());
  if (!psramFound()) {
    Serial.println("ERROR: Enable OPI PSRAM in Arduino IDE Tools.");
    return;
  }

  cachedJpeg = (uint8_t*)heap_caps_malloc(MAX_CACHED_JPEG,
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!cachedJpeg) {
    Serial.println("ERROR: Cannot allocate JPEG cache in PSRAM.");
    return;
  }
  cameraReady = initCamera();
  if (!cameraReady) return;
  Serial.println("Camera initialized");

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("Connecting to Wi-Fi");
  for (int attempt = 0; attempt < 40 && WiFi.status()!=WL_CONNECTED; ++attempt) {
    delay(500);
    Serial.print('.');
  }
  Serial.println();
  if (WiFi.status()!=WL_CONNECTED) {
    Serial.println("Wi-Fi connection failed. Check secrets.h and use a 2.4 GHz network.");
    return;
  }

  startDetectionServer();
}

void loop() {
  server.handleClient();
  delay(2);
}
