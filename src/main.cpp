#include <Arduino.h>
#include <driver/i2s.h>
#include <math.h>
#include <SD.h>
#include <SPI.h>

// Prueba de audio: sirena dub estilo patch modular (LFO diente de sierra -> FM de VCO
// cuadrado -> VCA -> delay), sonando siempre. Controles: I4 = frecuencia del LFO,
// I3 = profundidad FM, I2 = frecuencia base del VCO, C0/S0 = tiempo de delay,
// C6/S6 = feedback de delay, I5 = nivel/volumen.
// El motor prioriza caracter analogico y baja aspereza digital.

constexpr i2s_port_t I2S_PORT = I2S_NUM_0;
constexpr int I2S_BCK_PIN = 13;
constexpr int I2S_WS_PIN = 27;
constexpr int I2S_DO_PIN = 14;

// Lineas de control/direccion del CD4067 y pin de entrada ADC.
constexpr int MUX_SIG_PIN = 35;
constexpr int MUX_S0_PIN = 16;
constexpr int MUX_S1_PIN = 17;
constexpr int MUX_S2_PIN = 19;
constexpr int MUX_S3_PIN = 18;
constexpr uint8_t MUX_CH_DELAY_TIME = 0;      // C0/S0
constexpr uint8_t MUX_CH_ENV_RELEASE = 1;     // I1/C1
constexpr uint8_t MUX_CH_VCO_BASE = 2;        // I2/C2
constexpr uint8_t MUX_CH_FM_DEPTH = 3;        // I3/C3
constexpr uint8_t MUX_CH_LFO_RATE = 4;        // I4/C4
constexpr uint8_t MUX_CH_VCA_LEVEL = 5;       // I5/C5
constexpr uint8_t MUX_CH_DELAY_FEEDBACK = 6;  // C6/S6
constexpr uint8_t MUX_CH_SAMPLE_LEVEL = 7;    // I7/C7
constexpr uint8_t MUX_CH_SAMPLE_TEMPO = 8;    // I8/C8
constexpr int BTN_RED_PIN = 4;          // Rojo: compuerta manual (mantener)
constexpr int BTN_WHITE_PIN = 21;       // Blanco: alterna modo AUTO/MANUAL
constexpr int BTN_BLUE_PIN = 22;        // Azul: cambia forma de onda del LFO
constexpr int BTN_GREEN_PIN = 23;       // Verde: dispara reproduccion WAV desde SD

constexpr int SD_CS_PIN = 33;
constexpr int SD_SCK_PIN = 25;
constexpr int SD_MOSI_PIN = 26;
constexpr int SD_MISO_PIN = 34;
constexpr uint32_t SD_SPI_HZ = 4000000;

constexpr int SAMPLE_RATE = 44100;
constexpr int BUFFER_SIZE = 512;
constexpr uint32_t CONTROL_UPDATE_MS = 12;
constexpr uint32_t DEBOUNCE_MS = 60;
constexpr uint32_t RED_LONG_PRESS_MS = 2000;
constexpr uint32_t GREEN_LONG_PRESS_MS = 2000;
constexpr uint16_t SAMPLE_SD_BLOCK_BYTES = 1536;
constexpr uint16_t SAMPLE_RING_CAPACITY = 1024;
constexpr uint16_t SAMPLE_RING_LOW_WATER = 512;
constexpr uint16_t SAMPLE_PREROLL_SAMPLES = 256;
constexpr uint16_t SAMPLE_ANALYSIS_BLOCK_BYTES = 512;
constexpr float SAMPLE_TARGET_RMS = 0.70f;
constexpr float SAMPLE_FADE_MS = 10.0f;
constexpr float SAMPLE_FADE_STEP = 1.0f / ((SAMPLE_FADE_MS * SAMPLE_RATE / 1000.0f) > 1.0f ? (SAMPLE_FADE_MS * SAMPLE_RATE / 1000.0f) : 1.0f);
constexpr float SAMPLE_OUTPUT_SMOOTH_ALPHA = 0.72f;
constexpr float SAMPLE_UNDERRUN_DECAY = 0.98f;
constexpr float SAMPLE_OUTPUT_SLEW_MAX = 0.25f;
constexpr float SAMPLE_OUTPUT_SLEW_FAST_MULT = 1.0f;
constexpr float SAMPLE_DC_BLOCK_R = 0.995f;
constexpr float SAMPLE_POST_LP_ALPHA = 0.55f;
constexpr float SAMPLE_POST_LP_ALPHA_FAST_MIN = 0.28f;
constexpr float SAMPLE_FAST_AA_ALPHA_BASE = 0.42f;
constexpr float SAMPLE_FAST_AA_ALPHA_MIN = 0.20f;
constexpr float SAMPLE_FAST_AA_BLEND_MAX = 0.42f;
constexpr float SAMPLE_SRC_STEP_MIN = 0.5f;
constexpr float SAMPLE_SRC_STEP_MAX = 1.5f;
constexpr uint32_t BUTTON_CONTROL_SUPPRESS_MS = 140;

// Filtros de lectura/control para minimizar zipper noise.
constexpr float POT_SMOOTH_ALPHA = 0.09f;
constexpr float PARAM_SMOOTH_ALPHA = 0.0017f;
constexpr float PARAM_ALPHA_BOOST_MAX = 0.0030f;
constexpr float PARAM_MAX_STEP_PER_SAMPLE = 0.0018f;
constexpr float POT_NORMALIZED_DEADBAND = 0.012f;

// Endurecimiento de lectura MUX/ADC para reducir ruido de conversion y arrastre.
constexpr uint16_t MUX_SETTLE_US = 500;
constexpr uint16_t MUX_INTER_SAMPLE_US = 60;
constexpr uint8_t MUX_DUMMY_READS = 3;
constexpr uint8_t MUX_AVG_SAMPLES = 8;

// Rangos de controles de sintesis.
constexpr float LFO_RATE_MIN_HZ = 0.00001f;
constexpr float LFO_RATE_MAX_HZ = 10.0f;
constexpr float VCO_BASE_MIN_HZ = 10.0f;
constexpr float VCO_BASE_MAX_HZ = 4000.0f;
constexpr float VCA_LEVEL_MAX = 0.5f;
constexpr float SAMPLE_TEMPO_MIN = 0.5f;
constexpr float SAMPLE_TEMPO_MAX = 1.5f;
constexpr float SAMPLE_TEMPO_CENTER_DEADZONE = 0.012f;
constexpr float VCA_HARD_MUTE_POT_NORM = 0.08f;

// Voz/timbre tipo dub analogo.
constexpr float OUTPUT_GAIN = 0.30f;
constexpr float DUTY_CYCLE = 0.45f;
constexpr float VCO_TONE_ALPHA = 0.18f;

// Delay dub calibrado para sirena: rango musical y repeticiones controladas.
constexpr float DELAY_TIME_MS = 1800.0f;
constexpr float DELAY_TIME_MIN_MS = 60.0f;
constexpr int DELAY_SAMPLE_RATE = 7000;
constexpr int DELAY_BUFFER_SAMPLES = static_cast<int>(DELAY_SAMPLE_RATE * DELAY_TIME_MS / 1000.0f);
constexpr float DELAY_FEEDBACK_MIN = 0.0f;
constexpr float DELAY_FEEDBACK_MAX = 1.0f;
constexpr float DELAY_MIX = 0.32f;
constexpr float DELAY_WET_TRIM = 0.85f;
constexpr float DELAY_INPUT_SEND = 0.70f;
constexpr float DELAY_FEEDBACK_DARKEN_ALPHA = 0.12f;
constexpr float DELAY_OFF_TIME_NORM = 0.02f;
constexpr bool SYNTH_DELAY_ENABLED = true;
constexpr float MIX_PATH_TRIM = 0.86f;
constexpr float MIX_PEAK_GUARD = 0.92f;

// Envelope para trigger manual.
constexpr float ENV_ATTACK_MS = 1.0f;
constexpr float ENV_DECAY_MS = 10000.0f;
constexpr float ENV_SUSTAIN_LEVEL = 1.0f;
constexpr float ENV_SUSTAIN_MS = 10000.0f;
constexpr float ENV_RELEASE_MIN_MS = 0.1f;
constexpr float ENV_RELEASE_MAX_MS = 10000.0f;

// Limpieza de salida.
constexpr float DC_BLOCK_R = 0.995f;
constexpr float OUTPUT_LP_ALPHA = 0.08f;
constexpr float FM_SLEW_ALPHA = 0.012f;
constexpr float GATE_SMOOTH_ALPHA = 0.01f;
constexpr float VCA_POT_MIN_NORM = 0.045f;
constexpr float VCA_POT_MAX_NORM = 0.995f;
constexpr float VCA_AUDIO_TAPER = 1.6f;
constexpr uint8_t BUTTON_EVENT_QUEUE_CAPACITY = 16;

float carrierPhase = 0.0f;
double lfoPhase = 0.0;
float vcoToneState = 0.0f;
float fmHzSmoothed = 440.0f;
float delayFeedbackFiltered = 0.0f;
float dcBlockX1 = 0.0f;
float dcBlockY1 = 0.0f;
float outputLpState = 0.0f;
int16_t delayBuffer[DELAY_BUFFER_SAMPLES] = {};
int delayIndex = 0;
int delayWritePhase = 0;

// Estado de controles (I2, I3, I4, I5): valor crudo suavizado y normalizado [0..1].
float muxRawSmoothDelayTime = 2048.0f;
float muxRawSmoothEnvRelease = 2048.0f;
float muxRawSmoothVcoBase = 2048.0f;
float muxRawSmoothFmDepth = 2048.0f;
float muxRawSmoothLfoRate = 2048.0f;
float muxRawSmoothVcaLevel = 2048.0f;
float muxRawSmoothDelayFeedback = 2048.0f;
float muxRawSmoothSampleLevel = 2048.0f;
float muxRawSmoothSampleTempo = 2048.0f;
float potDelayTimeNorm = 0.5f;
float potEnvReleaseNorm = 0.5f;
float potVcoBaseNorm = 0.5f;
float potFmDepthNorm = 0.5f;
float potLfoRateNorm = 0.5f;
float potVcaLevel = 0.5f;
float potDelayFeedbackNorm = 0.3f;
float potSampleLevelNorm = 0.5f;
float potSampleTempoNorm = 0.5f;
portMUX_TYPE controlMux = portMUX_INITIALIZER_UNLOCKED;
float smoothedDelayTimeNorm = 0.5f;
float smoothedEnvReleaseNorm = 0.5f;
float smoothedVcoBaseNorm = 0.5f;
float smoothedFmDepthNorm = 0.5f;
float smoothedLfoRateNorm = 0.5f;
float smoothedVcaLevel = 0.5f;
float smoothedDelayFeedbackNorm = 0.3f;
float smoothedSampleLevelNorm = 0.5f;
float smoothedSampleTempoNorm = 0.5f;
uint32_t lastControlMs = 0;
uint8_t muxScanIndex = 0;
bool autoMode = true;
bool autoModePrev = true;
bool manualGateHeld = false;
bool manualGateHeldPrev = false;
float gateLevel = 1.0f;

enum class EnvelopeStage : uint8_t {
  Idle = 0,
  Attack = 1,
  Decay = 2,
  Sustain = 3,
  Release = 4
};

EnvelopeStage envelopeStage = EnvelopeStage::Idle;
float envelopeLevel = 0.0f;
uint32_t envelopeSustainSamples = 0;

enum class LfoWaveform : uint8_t {
  SawDown = 0,
  Sine = 1,
  SawUp = 2,
  Square = 3,
  Count = 4
};

enum class LfoStartPoint : uint8_t {
  ZeroRising = 0,
  Peak = 1,
  ZeroFalling = 2,
  Trough = 3,
  Count = 4
};

LfoWaveform lfoWaveform = LfoWaveform::SawDown;
LfoStartPoint lfoStartPoint = LfoStartPoint::ZeroRising;
bool redLastReading = HIGH;
bool redStableState = HIGH;
uint32_t redLastChangeMs = 0;
bool whiteLastReading = HIGH;
bool whiteStableState = HIGH;
uint32_t whiteLastChangeMs = 0;
bool blueLastReading = HIGH;
bool blueStableState = HIGH;
uint32_t blueLastChangeMs = 0;
bool greenLastReading = HIGH;
bool greenStableState = HIGH;
uint32_t greenLastChangeMs = 0;
uint32_t greenPressedStartMs = 0;
bool greenLongPressLatched = false;
uint32_t redPressedStartMs = 0;
bool redLongPressLatched = false;

bool sdInitialized = false;
File samplePlaybackFile;
bool samplePlaybackActive = false;
uint8_t samplePlaybackChannels = 0;
uint16_t samplePlaybackBits = 0;
uint32_t samplePlaybackRateHz = 0;
uint32_t samplePlaybackDataBytesRemaining = 0;
String samplePlaybackPath;
String samplePreferredPath;
bool sampleMetaReady = false;
uint8_t sampleMetaChannels = 0;
uint16_t sampleMetaBits = 0;
uint32_t sampleMetaRateHz = 0;
uint32_t sampleMetaDataOffset = 0;
uint32_t sampleMetaDataBytes = 0;
float sampleMetaGain = 1.0f;
File sampleAnalysisFile;
bool sampleAnalysisPending = false;
uint32_t sampleAnalysisBytesRemaining = 0;
uint32_t sampleAnalysisFrames = 0;
uint32_t sampleAnalysisPeak = 0;
uint64_t sampleAnalysisEnergy = 0;
float samplePlaybackGain = 1.0f;
uint8_t samplePlaybackReadBuffer[SAMPLE_SD_BLOCK_BYTES] = {};
uint16_t samplePlaybackReadPos = 0;
uint16_t samplePlaybackReadValid = 0;
volatile uint32_t sampleRingReadIndex = 0;
volatile uint32_t sampleRingWriteIndex = 0;
int16_t sampleRingBuffer[SAMPLE_RING_CAPACITY] = {};
volatile bool samplePlaybackFeeding = false;
float samplePlaybackFadeGain = 0.0f;
float samplePlaybackLastValue = 0.0f;
float sampleDcX1 = 0.0f;
float sampleDcY1 = 0.0f;
float samplePostLp = 0.0f;
float sampleFastAaState = 0.0f;
float sampleTempoPhase = 0.0f;
float sampleResampleP = 0.0f;
float sampleResampleA = 0.0f;
float sampleResampleB = 0.0f;
float sampleResampleN = 0.0f;
bool sampleResampleReady = false;
TaskHandle_t sampleStreamTaskHandle = nullptr;
TaskHandle_t controlTaskHandle = nullptr;
volatile bool sampleStartRequest = false;
volatile bool sampleNextRequest = false;
volatile bool sampleOutputEnabled = false;
uint32_t suppressControlUntilMs = 0;

enum class ButtonEventType : uint8_t {
  CycleWaveform = 0,
  ToggleAutoMode,
  CycleLfoStartPoint,
  TriggerSample,
  NextSample
};

ButtonEventType buttonEventQueue[BUTTON_EVENT_QUEUE_CAPACITY] = {};
uint8_t buttonEventReadIndex = 0;
uint8_t buttonEventWriteIndex = 0;

bool initSdCard();
String findFirstWavPath();
String findNextWavPath(const String &currentPath);

float clampf(float value, float minValue, float maxValue) {
  if (value < minValue) {
    return minValue;
  }
  if (value > maxValue) {
    return maxValue;
  }
  return value;
}

float mapLinear(float normalized, float minValue, float maxValue) {
  return minValue + clampf(normalized, 0.0f, 1.0f) * (maxValue - minValue);
}

float mapControlCurve(float normalized, float minValue, float maxValue, uint8_t power) {
  float x = clampf(normalized, 0.0f, 1.0f);
  float curved = x;
  for (uint8_t i = 1; i < power; ++i) {
    curved *= x;
  }
  return mapLinear(curved, minValue, maxValue);
}

float mapSampleTempo(float normalized) {
  float x = clampf(normalized, 0.0f, 1.0f);
  float low = 0.5f - SAMPLE_TEMPO_CENTER_DEADZONE;
  float high = 0.5f + SAMPLE_TEMPO_CENTER_DEADZONE;
  if (x < low) {
    return mapLinear(x / low, SAMPLE_TEMPO_MIN, 1.0f);
  }
  if (x > high) {
    return mapLinear((x - high) / (1.0f - high), 1.0f, SAMPLE_TEMPO_MAX);
  }
  return 1.0f;
}

float normalizePot(float raw) {
  float normalized = clampf(raw / 4095.0f, 0.0f, 1.0f);
  if (normalized <= POT_NORMALIZED_DEADBAND) {
    return 0.0f;
  }
  if (normalized >= 1.0f - POT_NORMALIZED_DEADBAND) {
    return 1.0f;
  }
  return normalized;
}

float cubicHermite(float p0, float p1, float p2, float p3, float t) {
  float c0 = p1;
  float c1 = 0.5f * (p2 - p0);
  float c2 = p0 - 2.5f * p1 + 2.0f * p2 - 0.5f * p3;
  float c3 = 0.5f * (p3 - p0) + 1.5f * (p1 - p2);
  return ((c3 * t + c2) * t + c1) * t + c0;
}

void clearSynthAudioState(bool clearDelayBufferState) {
  outputLpState = 0.0f;
  dcBlockX1 = 0.0f;
  dcBlockY1 = 0.0f;
  delayFeedbackFiltered = 0.0f;
  delayWritePhase = 0;
  if (clearDelayBufferState) {
    for (int i = 0; i < DELAY_BUFFER_SAMPLES; ++i) {
      delayBuffer[i] = 0;
    }
    delayIndex = 0;
  }
}

void clearDelayState() {
  delayFeedbackFiltered = 0.0f;
  delayWritePhase = 0;
  for (int i = 0; i < DELAY_BUFFER_SAMPLES; ++i) {
    delayBuffer[i] = 0;
  }
  delayIndex = 0;
}

bool enqueueButtonEvent(ButtonEventType eventType) {
  uint8_t nextWrite = static_cast<uint8_t>((buttonEventWriteIndex + 1) % BUTTON_EVENT_QUEUE_CAPACITY);
  if (nextWrite == buttonEventReadIndex) {
    return false;
  }
  buttonEventQueue[buttonEventWriteIndex] = eventType;
  buttonEventWriteIndex = nextWrite;
  return true;
}

bool dequeueButtonEvent(ButtonEventType &eventType) {
  if (buttonEventReadIndex == buttonEventWriteIndex) {
    return false;
  }
  eventType = buttonEventQueue[buttonEventReadIndex];
  buttonEventReadIndex = static_cast<uint8_t>((buttonEventReadIndex + 1) % BUTTON_EVENT_QUEUE_CAPACITY);
  return true;
}

void processButtonEvents() {
  ButtonEventType eventType = ButtonEventType::CycleWaveform;
  while (dequeueButtonEvent(eventType)) {
    switch (eventType) {
      case ButtonEventType::CycleWaveform:
        lfoWaveform = static_cast<LfoWaveform>((static_cast<uint8_t>(lfoWaveform) + 1) % static_cast<uint8_t>(LfoWaveform::Count));
        break;
      case ButtonEventType::ToggleAutoMode:
        autoMode = !autoMode;
        break;
      case ButtonEventType::CycleLfoStartPoint:
        lfoStartPoint = static_cast<LfoStartPoint>((static_cast<uint8_t>(lfoStartPoint) + 1) % static_cast<uint8_t>(LfoStartPoint::Count));
        break;
      case ButtonEventType::TriggerSample:
        sampleStartRequest = true;
        break;
      case ButtonEventType::NextSample:
        sampleNextRequest = true;
        break;
      default:
        break;
    }
  }
}

float smoothParamAdaptive(float current, float target) {
  float delta = fabsf(target - current);
  if (delta < 0.00001f) {
    return target;
  }
  float alpha = PARAM_SMOOTH_ALPHA + clampf(delta * 0.06f, 0.0f, PARAM_ALPHA_BOOST_MAX);
  float step = (target - current) * alpha;
  step = clampf(step, -PARAM_MAX_STEP_PER_SAMPLE, PARAM_MAX_STEP_PER_SAMPLE);
  return current + step;
}

// Convierte la lectura normalizada del pot de volumen al rango [0..1] util real,
// compensando offset de hardware y aplicando una curva tipo audio-taper.
float mapVolumePotToLevel(float potNorm) {
  if (potNorm <= VCA_HARD_MUTE_POT_NORM) {
    return 0.0f;
  }
  float remapped = (potNorm - VCA_POT_MIN_NORM) / (VCA_POT_MAX_NORM - VCA_POT_MIN_NORM);
  remapped = clampf(remapped, 0.0f, 1.0f);
  return powf(remapped, VCA_AUDIO_TAPER) * VCA_LEVEL_MAX;
}

float computeLfoValue(float phaseNorm, float phaseRad, LfoWaveform waveform) {
  switch (waveform) {
    case LfoWaveform::Sine:
      return sinf(phaseRad);
    case LfoWaveform::SawUp:
      return -1.0f + 2.0f * phaseNorm;
    case LfoWaveform::Square:
      return (phaseNorm < 0.5f) ? 1.0f : -1.0f;
    case LfoWaveform::SawDown:
    default:
      return 1.0f - 2.0f * phaseNorm;
  }
}

float getLfoStartPhaseNorm(LfoWaveform waveform, LfoStartPoint startPoint) {
  constexpr float kNearOne = 0.9999f;
  switch (waveform) {
    case LfoWaveform::Sine:
      switch (startPoint) {
        case LfoStartPoint::ZeroRising:
          return 0.0f;
        case LfoStartPoint::Peak:
          return 0.25f;
        case LfoStartPoint::ZeroFalling:
          return 0.5f;
        case LfoStartPoint::Trough:
        default:
          return 0.75f;
      }
    case LfoWaveform::SawUp:
      switch (startPoint) {
        case LfoStartPoint::ZeroRising:
          return 0.5f;
        case LfoStartPoint::Peak:
          return kNearOne;
        case LfoStartPoint::ZeroFalling:
          return 0.5f;
        case LfoStartPoint::Trough:
        default:
          return 0.0f;
      }
    case LfoWaveform::Square:
      switch (startPoint) {
        case LfoStartPoint::ZeroRising:
          return 0.0f;
        case LfoStartPoint::Peak:
          return 0.25f;
        case LfoStartPoint::ZeroFalling:
          return 0.5f;
        case LfoStartPoint::Trough:
        default:
          return 0.75f;
      }
    case LfoWaveform::SawDown:
    default:
      switch (startPoint) {
        case LfoStartPoint::ZeroRising:
          return 0.5f;
        case LfoStartPoint::Peak:
          return 0.0f;
        case LfoStartPoint::ZeroFalling:
          return 0.5f;
        case LfoStartPoint::Trough:
        default:
          return kNearOne;
      }
  }
}

// PolyBLEP: reduce aliasing del pulso para un sonido menos digital.
float polyBlep(float phase, float dt) {
  if (phase < dt) {
    float t = phase / dt;
    return t + t - t * t - 1.0f;
  }
  if (phase > 1.0f - dt) {
    float t = (phase - 1.0f) / dt;
    return t * t + t + t + 1.0f;
  }
  return 0.0f;
}

void selectMuxChannel(uint8_t channel) {
  digitalWrite(MUX_S0_PIN, channel & 0x01);
  digitalWrite(MUX_S1_PIN, (channel >> 1) & 0x01);
  digitalWrite(MUX_S2_PIN, (channel >> 2) & 0x01);
  digitalWrite(MUX_S3_PIN, (channel >> 3) & 0x01);
}

int readMuxRaw(uint8_t channel) {
  selectMuxChannel(channel);
  delayMicroseconds(MUX_SETTLE_US);

  for (uint8_t i = 0; i < MUX_DUMMY_READS; ++i) {
    analogRead(MUX_SIG_PIN);
    delayMicroseconds(MUX_INTER_SAMPLE_US);
  }

  uint32_t sum = 0;
  for (uint8_t i = 0; i < MUX_AVG_SAMPLES; ++i) {
    sum += static_cast<uint32_t>(analogRead(MUX_SIG_PIN));
    if (i + 1 < MUX_AVG_SAMPLES) {
      delayMicroseconds(MUX_INTER_SAMPLE_US);
    }
  }
  return static_cast<int>(sum / MUX_AVG_SAMPLES);
}

float readSmoothedNormalized(uint8_t channel, float& rawSmooth, float previousNormalized) {
  rawSmooth += POT_SMOOTH_ALPHA * (readMuxRaw(channel) - rawSmooth);
  float normalized = normalizePot(rawSmooth);
  if (normalized != 0.0f && normalized != 1.0f &&
      fabsf(normalized - previousNormalized) < POT_NORMALIZED_DEADBAND) {
    return previousNormalized;
  }
  return normalized;
}

uint32_t readLE32(File &f) {
  uint8_t b[4] = {0, 0, 0, 0};
  if (f.read(b, 4) != 4) {
    return 0;
  }
  return static_cast<uint32_t>(b[0]) |
         (static_cast<uint32_t>(b[1]) << 8) |
         (static_cast<uint32_t>(b[2]) << 16) |
         (static_cast<uint32_t>(b[3]) << 24);
}

uint16_t readLE16(File &f) {
  uint8_t b[2] = {0, 0};
  if (f.read(b, 2) != 2) {
    return 0;
  }
  return static_cast<uint16_t>(b[0]) | (static_cast<uint16_t>(b[1]) << 8);
}

bool parseWavHeader(File &f, uint8_t &channels, uint32_t &rateHz, uint16_t &bitsPerSample, uint32_t &dataBytes) {
  channels = 0;
  rateHz = 0;
  bitsPerSample = 0;
  dataBytes = 0;

  char riff[4];
  if (f.read(reinterpret_cast<uint8_t *>(riff), 4) != 4 || strncmp(riff, "RIFF", 4) != 0) {
    return false;
  }

  (void)readLE32(f);

  char wave[4];
  if (f.read(reinterpret_cast<uint8_t *>(wave), 4) != 4 || strncmp(wave, "WAVE", 4) != 0) {
    return false;
  }

  bool gotFmt = false;
  bool gotData = false;
  uint16_t audioFormat = 0;

  while (f.available()) {
    char chunkId[4];
    if (f.read(reinterpret_cast<uint8_t *>(chunkId), 4) != 4) {
      break;
    }

    uint32_t chunkSize = readLE32(f);
    uint32_t dataStart = f.position();

    if (strncmp(chunkId, "fmt ", 4) == 0) {
      if (chunkSize < 16) {
        return false;
      }
      audioFormat = readLE16(f);
      channels = static_cast<uint8_t>(readLE16(f));
      rateHz = readLE32(f);
      (void)readLE32(f);
      (void)readLE16(f);
      bitsPerSample = readLE16(f);
      gotFmt = true;
    } else if (strncmp(chunkId, "data", 4) == 0) {
      dataBytes = chunkSize;
      gotData = true;
      break;
    }

    uint32_t nextPos = dataStart + chunkSize + (chunkSize & 0x01);
    f.seek(nextPos);
  }

  bool pcmClassic = (audioFormat == 1);
  bool pcmExtensible = (audioFormat == 0xFFFE);

  return gotFmt && gotData && (pcmClassic || pcmExtensible) &&
         ((channels == 1) || (channels == 2)) && (bitsPerSample == 16);
}

int16_t decodePcm16Mono(const uint8_t *frame, uint8_t channels) {
  int16_t left = static_cast<int16_t>(static_cast<uint16_t>(frame[0]) |
                                      (static_cast<uint16_t>(frame[1]) << 8));
  if (channels == 1) {
    return left;
  }
  int16_t right = static_cast<int16_t>(static_cast<uint16_t>(frame[2]) |
                                       (static_cast<uint16_t>(frame[3]) << 8));
  return static_cast<int16_t>((static_cast<int32_t>(left) + static_cast<int32_t>(right)) / 2);
}

float calculateSampleGain(uint64_t energy, uint32_t frames, uint32_t peak) {
  if (frames == 0 || peak == 0) {
    return 1.0f;
  }
  float rms = sqrtf(static_cast<float>(energy) / static_cast<float>(frames));
  return fminf(SAMPLE_TARGET_RMS * 32768.0f / rms, 32768.0f / static_cast<float>(peak));
}

void analyzeSampleBlock() {
  uint8_t buffer[SAMPLE_ANALYSIS_BLOCK_BYTES];
  uint32_t bytesToRead = sampleAnalysisBytesRemaining < SAMPLE_ANALYSIS_BLOCK_BYTES
      ? sampleAnalysisBytesRemaining : SAMPLE_ANALYSIS_BLOCK_BYTES;
  if (bytesToRead > 0) {
    size_t bytesRead = sampleAnalysisFile.read(buffer, bytesToRead);
    if (bytesRead != bytesToRead) {
      Serial.println("Sample level analysis failed: incomplete WAV data");
      sampleAnalysisFile.close();
      sampleAnalysisPending = false;
      sampleMetaReady = false;
      sampleStartRequest = false;
      return;
    }

    uint8_t frameBytes = sampleMetaChannels * 2;
    for (uint32_t i = 0; i < bytesToRead; i += frameBytes) {
      int32_t sample = decodePcm16Mono(buffer + i, sampleMetaChannels);
      uint32_t magnitude = static_cast<uint32_t>(sample < 0 ? -sample : sample);
      if (magnitude > sampleAnalysisPeak) {
        sampleAnalysisPeak = magnitude;
      }
      sampleAnalysisEnergy += static_cast<uint64_t>(sample * sample);
      ++sampleAnalysisFrames;
    }
    sampleAnalysisBytesRemaining -= bytesToRead;
  }

  if (sampleAnalysisBytesRemaining == 0) {
    sampleMetaGain = calculateSampleGain(sampleAnalysisEnergy, sampleAnalysisFrames, sampleAnalysisPeak);
    sampleAnalysisFile.close();
    sampleAnalysisPending = false;
  }
}

bool prepareSampleMetadata() {
  if (sampleAnalysisFile) {
    sampleAnalysisFile.close();
  }
  sampleAnalysisPending = false;
  sampleMetaReady = false;
  if (!sdInitialized && !initSdCard()) {
    return false;
  }
  sdInitialized = true;

  String selectedPath = samplePreferredPath;
  if (selectedPath.length() == 0 || !SD.exists(selectedPath)) {
    selectedPath = findFirstWavPath();
    samplePreferredPath = selectedPath;
  }
  if (selectedPath.length() == 0) {
    sampleMetaReady = false;
    return false;
  }

  File f = SD.open(selectedPath, FILE_READ);
  if (!f) {
    sampleMetaReady = false;
    return false;
  }

  uint8_t channels = 0;
  uint32_t rateHz = 0;
  uint16_t bitsPerSample = 0;
  uint32_t dataBytes = 0;
  bool valid = parseWavHeader(f, channels, rateHz, bitsPerSample, dataBytes);
  uint32_t dataOffset = static_cast<uint32_t>(f.position());

  if (!valid || bitsPerSample != 16 || (channels != 1 && channels != 2) ||
      rateHz != static_cast<uint32_t>(SAMPLE_RATE) ||
      dataOffset > f.size() || dataBytes > f.size() - dataOffset ||
      dataBytes % (channels * 2) != 0) {
    Serial.println("Sample metadata invalid or WAV data incomplete");
    f.close();
    return false;
  }

  samplePreferredPath = selectedPath;
  sampleMetaChannels = channels;
  sampleMetaBits = bitsPerSample;
  sampleMetaRateHz = rateHz;
  sampleMetaDataOffset = dataOffset;
  sampleMetaDataBytes = dataBytes;
  sampleMetaGain = 1.0f;
  sampleAnalysisFile = f;
  sampleAnalysisBytesRemaining = dataBytes;
  sampleAnalysisFrames = 0;
  sampleAnalysisPeak = 0;
  sampleAnalysisEnergy = 0;
  sampleAnalysisPending = true;
  sampleMetaReady = true;
  return true;
}

bool hasWavExtension(const String &name) {
  String lower = name;
  lower.toLowerCase();
  return lower.endsWith(".wav");
}

String findFirstWavPath() {
  File root = SD.open("/");
  if (!root || !root.isDirectory()) {
    if (root) {
      root.close();
    }
    return "";
  }

  String selectedPath;
  while (true) {
    File entry = root.openNextFile();
    if (!entry) {
      break;
    }
    if (!entry.isDirectory()) {
      String name = String(entry.name());
      if (hasWavExtension(name)) {
        selectedPath = name.startsWith("/") ? name : ("/" + name);
        entry.close();
        break;
      }
    }
    entry.close();
  }
  root.close();
  return selectedPath;
}

String findNextWavPath(const String &currentPath) {
  File root = SD.open("/");
  if (!root || !root.isDirectory()) {
    if (root) {
      root.close();
    }
    return "";
  }

  String firstPath;
  String nextPath;
  bool foundCurrent = false;

  while (true) {
    File entry = root.openNextFile();
    if (!entry) {
      break;
    }

    if (!entry.isDirectory()) {
      String name = String(entry.name());
      if (hasWavExtension(name)) {
        String path = name.startsWith("/") ? name : ("/" + name);
        if (firstPath.length() == 0) {
          firstPath = path;
        }
        if (path == currentPath) {
          foundCurrent = true;
        } else if (foundCurrent && nextPath.length() == 0) {
          nextPath = path;
          entry.close();
          break;
        }
      }
    }
    entry.close();
  }

  root.close();

  if (nextPath.length() > 0) {
    return nextPath;
  }

  return firstPath;
}

bool selectNextSampleFromSd() {
  if (!sdInitialized && !initSdCard()) {
    return false;
  }
  sdInitialized = true;

  String currentPath = samplePreferredPath;
  if (currentPath.length() == 0 || !SD.exists(currentPath)) {
    currentPath = findFirstWavPath();
  }

  String nextPath = findNextWavPath(currentPath);
  if (nextPath.length() == 0) {
    return false;
  }

  samplePreferredPath = nextPath;
  sampleMetaReady = false;
  return prepareSampleMetadata();
}

bool initSdCard() {
  SPI.begin(SD_SCK_PIN, SD_MISO_PIN, SD_MOSI_PIN, SD_CS_PIN);
  pinMode(SD_CS_PIN, OUTPUT);
  digitalWrite(SD_CS_PIN, HIGH);
  if (!SD.begin(SD_CS_PIN, SPI, SD_SPI_HZ)) {
    Serial.println("SD init failed");
    return false;
  }
  return true;
}

void stopSamplePlayback() {
  if (samplePlaybackFile) {
    samplePlaybackFile.close();
  }
  samplePlaybackActive = false;
  samplePlaybackFeeding = false;
  samplePlaybackChannels = 0;
  samplePlaybackBits = 0;
  samplePlaybackRateHz = 0;
  samplePlaybackGain = 1.0f;
  samplePlaybackDataBytesRemaining = 0;
  samplePlaybackPath = "";
  samplePlaybackReadPos = 0;
  samplePlaybackReadValid = 0;
  sampleRingReadIndex = 0;
  sampleRingWriteIndex = 0;
  samplePlaybackFadeGain = 0.0f;
  samplePlaybackLastValue = 0.0f;
  sampleDcX1 = 0.0f;
  sampleDcY1 = 0.0f;
  samplePostLp = 0.0f;
  sampleFastAaState = 0.0f;
  sampleResampleP = 0.0f;
  sampleTempoPhase = 0.0f;
  sampleResampleA = 0.0f;
  sampleResampleB = 0.0f;
  sampleResampleN = 0.0f;
  sampleResampleReady = false;
  sampleOutputEnabled = false;
}

uint32_t sampleRingAvailable() {
  uint32_t write = sampleRingWriteIndex;
  uint32_t read = sampleRingReadIndex;
  return write - read;
}

uint32_t sampleRingFree() {
  return static_cast<uint32_t>(SAMPLE_RING_CAPACITY) - sampleRingAvailable();
}

bool sampleRingPush(int16_t value) {
  if (sampleRingFree() == 0) {
    return false;
  }
  uint32_t write = sampleRingWriteIndex;
  sampleRingBuffer[write & (SAMPLE_RING_CAPACITY - 1)] = value;
  sampleRingWriteIndex = write + 1;
  return true;
}

bool sampleRingPop(int16_t &value) {
  if (sampleRingAvailable() == 0) {
    return false;
  }
  uint32_t read = sampleRingReadIndex;
  value = sampleRingBuffer[read & (SAMPLE_RING_CAPACITY - 1)];
  sampleRingReadIndex = read + 1;
  return true;
}

bool refillSamplePlaybackBuffer() {
  if (!samplePlaybackActive || !samplePlaybackFile || samplePlaybackDataBytesRemaining == 0) {
    samplePlaybackReadPos = 0;
    samplePlaybackReadValid = 0;
    return false;
  }

  uint32_t pending = samplePlaybackDataBytesRemaining;
  size_t bytesToRead = static_cast<size_t>((pending > SAMPLE_SD_BLOCK_BYTES) ? SAMPLE_SD_BLOCK_BYTES : pending);
  size_t bytesRead = samplePlaybackFile.read(samplePlaybackReadBuffer, bytesToRead);
  samplePlaybackReadPos = 0;
  samplePlaybackReadValid = static_cast<uint16_t>(bytesRead);

  if (bytesRead == 0) {
    stopSamplePlayback();
    return false;
  }
  return true;
}

bool readSamplePlaybackBytes(uint8_t *dst, uint8_t count) {
  for (uint8_t i = 0; i < count; ++i) {
    if (samplePlaybackReadPos >= samplePlaybackReadValid) {
      if (!refillSamplePlaybackBuffer()) {
        return false;
      }
    }
    dst[i] = samplePlaybackReadBuffer[samplePlaybackReadPos++];
  }
  return true;
}

bool startSamplePlaybackFromSd() {
  if (!sdInitialized && !initSdCard()) {
    return false;
  }
  sdInitialized = true;

  if (!sampleMetaReady || sampleAnalysisPending) {
    Serial.println("Sample is not ready");
    return false;
  }
  if (samplePreferredPath.length() == 0 || !SD.exists(samplePreferredPath)) {
    sampleMetaReady = false;
    Serial.println("Selected sample is no longer available");
    return false;
  }

  stopSamplePlayback();

  File f = SD.open(samplePreferredPath, FILE_READ);
  if (!f) {
    sampleMetaReady = false;
    return false;
  }

  if (!f.seek(sampleMetaDataOffset)) {
    f.close();
    sampleMetaReady = false;
    return false;
  }

  samplePlaybackFile = f;
  samplePlaybackChannels = sampleMetaChannels;
  samplePlaybackBits = sampleMetaBits;
  samplePlaybackRateHz = sampleMetaRateHz;
  samplePlaybackGain = sampleMetaGain;
  samplePlaybackDataBytesRemaining = sampleMetaDataBytes;
  samplePlaybackPath = samplePreferredPath;
  samplePlaybackReadPos = 0;
  samplePlaybackReadValid = 0;
  sampleRingReadIndex = 0;
  sampleRingWriteIndex = 0;
  samplePlaybackFadeGain = 0.0f;
  samplePlaybackLastValue = 0.0f;
  sampleDcX1 = 0.0f;
  sampleDcY1 = 0.0f;
  samplePostLp = 0.0f;
  sampleFastAaState = 0.0f;
  sampleResampleP = 0.0f;
  sampleTempoPhase = 0.0f;
  sampleResampleA = 0.0f;
  sampleResampleB = 0.0f;
  sampleResampleN = 0.0f;
  sampleResampleReady = false;
  sampleOutputEnabled = false;
  samplePlaybackActive = true;
  samplePlaybackFeeding = true;
  return true;
}

bool decodeNextSampleFromFile(int16_t &monoPcm) {
  if (!samplePlaybackFeeding || !samplePlaybackFile) {
    return false;
  }
  if (samplePlaybackDataBytesRemaining == 0) {
    samplePlaybackFeeding = false;
    if (samplePlaybackFile) {
      samplePlaybackFile.close();
    }
    return false;
  }

  uint8_t frameBytes = samplePlaybackChannels * 2;
  uint8_t frame[4] = {};
  if (samplePlaybackDataBytesRemaining < frameBytes || !readSamplePlaybackBytes(frame, frameBytes)) {
    samplePlaybackFeeding = false;
    if (samplePlaybackFile) {
      samplePlaybackFile.close();
    }
    return false;
  }
  monoPcm = decodePcm16Mono(frame, samplePlaybackChannels);
  samplePlaybackDataBytesRemaining -= frameBytes;

  if (samplePlaybackDataBytesRemaining == 0) {
    samplePlaybackFeeding = false;
    if (samplePlaybackFile) {
      samplePlaybackFile.close();
    }
  }
  return true;
}

void sampleStreamTask(void *param) {
  (void)param;
  while (true) {
    if (sampleNextRequest) {
      sampleNextRequest = false;
      if (!selectNextSampleFromSd()) {
        Serial.println("Failed to select next sample");
      }
    }

    if (sampleStartRequest) {
      if (!sampleMetaReady && !prepareSampleMetadata()) {
        sampleStartRequest = false;
        Serial.println("Failed to prepare sample");
      } else if (sampleMetaReady && !sampleAnalysisPending) {
        sampleStartRequest = false;
        if (!startSamplePlaybackFromSd()) {
          Serial.println("Failed to start sample");
        }
      }
    }

    if (samplePlaybackActive && samplePlaybackFeeding && sampleRingFree() >= SAMPLE_RING_LOW_WATER) {
      while (sampleRingFree() > 0 && samplePlaybackFeeding) {
        int16_t sampleMono = 0;
        if (!decodeNextSampleFromFile(sampleMono)) {
          break;
        }
        if (!sampleRingPush(sampleMono)) {
          break;
        }
      }
    }

    if (sampleAnalysisPending &&
        (!samplePlaybackActive || !samplePlaybackFeeding ||
         sampleRingAvailable() >= SAMPLE_RING_LOW_WATER + SAMPLE_PREROLL_SAMPLES)) {
      analyzeSampleBlock();
    }

    vTaskDelay(pdMS_TO_TICKS(1));
  }
}

void controlScanTask(void *param) {
  (void)param;
  uint32_t controlLastMs = 0;

  while (true) {
    uint32_t now = millis();
    if (now < suppressControlUntilMs || (now - controlLastMs) < CONTROL_UPDATE_MS) {
      vTaskDelay(pdMS_TO_TICKS(1));
      continue;
    }

    // Escaneo completo por ciclo para evitar arrastre entre canales y
    // asegurar que cada perilla actualice su propio parametro en cada tick.
    float nextDelayTimeNorm = readSmoothedNormalized(MUX_CH_DELAY_TIME, muxRawSmoothDelayTime, potDelayTimeNorm);
    float nextEnvReleaseNorm = readSmoothedNormalized(MUX_CH_ENV_RELEASE, muxRawSmoothEnvRelease, potEnvReleaseNorm);
    float nextVcoBaseNorm = readSmoothedNormalized(MUX_CH_VCO_BASE, muxRawSmoothVcoBase, potVcoBaseNorm);
    float nextFmDepthNorm = readSmoothedNormalized(MUX_CH_FM_DEPTH, muxRawSmoothFmDepth, potFmDepthNorm);
    float nextLfoRateNorm = readSmoothedNormalized(MUX_CH_LFO_RATE, muxRawSmoothLfoRate, potLfoRateNorm);
    float nextVcaLevel = readSmoothedNormalized(MUX_CH_VCA_LEVEL, muxRawSmoothVcaLevel, potVcaLevel);
    float nextDelayFeedbackNorm = readSmoothedNormalized(MUX_CH_DELAY_FEEDBACK, muxRawSmoothDelayFeedback, potDelayFeedbackNorm);
    float nextSampleLevelNorm = readSmoothedNormalized(MUX_CH_SAMPLE_LEVEL, muxRawSmoothSampleLevel, potSampleLevelNorm);
    float nextSampleTempoNorm = readSmoothedNormalized(MUX_CH_SAMPLE_TEMPO, muxRawSmoothSampleTempo, potSampleTempoNorm);

    portENTER_CRITICAL(&controlMux);
    potDelayTimeNorm = nextDelayTimeNorm;
    potEnvReleaseNorm = nextEnvReleaseNorm;
    potVcoBaseNorm = nextVcoBaseNorm;
    potFmDepthNorm = nextFmDepthNorm;
    potLfoRateNorm = nextLfoRateNorm;
    potVcaLevel = nextVcaLevel;
    potDelayFeedbackNorm = nextDelayFeedbackNorm;
    potSampleLevelNorm = nextSampleLevelNorm;
    potSampleTempoNorm = nextSampleTempoNorm;
    portEXIT_CRITICAL(&controlMux);

    controlLastMs = now;
  }
}

float getNextSamplePlaybackValue() {
  if (!samplePlaybackActive) {
    samplePlaybackLastValue = 0.0f;
    sampleDcX1 = 0.0f;
    sampleDcY1 = 0.0f;
    samplePostLp = 0.0f;
    sampleFastAaState = 0.0f;
    sampleResampleP = 0.0f;
    sampleTempoPhase = 0.0f;
    sampleResampleA = 0.0f;
    sampleResampleB = 0.0f;
    sampleResampleN = 0.0f;
    sampleResampleReady = false;
    return 0.0f;
  }

  if (!sampleOutputEnabled) {
    if (sampleRingAvailable() >= SAMPLE_PREROLL_SAMPLES || !samplePlaybackFeeding) {
      sampleOutputEnabled = true;
      sampleTempoPhase = 0.0f;
      sampleResampleReady = false;
    } else {
      return 0.0f;
    }
  }

    float tempoRatio = mapSampleTempo(smoothedSampleTempoNorm);
    float sourceRateRatio = (samplePlaybackRateHz > 0)
      ? (static_cast<float>(samplePlaybackRateHz) / static_cast<float>(SAMPLE_RATE))
      : 1.0f;
    float playbackStep = clampf(tempoRatio * sourceRateRatio, SAMPLE_SRC_STEP_MIN, SAMPLE_SRC_STEP_MAX);

  bool hasData = true;
  if (!sampleResampleReady) {
    int16_t pcmA = 0;
    if (!sampleRingPop(pcmA)) {
      hasData = false;
    } else {
      int16_t pcmB = pcmA;
      (void)sampleRingPop(pcmB);
      int16_t pcmN = pcmB;
      (void)sampleRingPop(pcmN);
      sampleResampleP = static_cast<float>(pcmA) / 32767.0f;
      sampleResampleA = static_cast<float>(pcmA) / 32767.0f;
      sampleResampleB = static_cast<float>(pcmB) / 32767.0f;
      sampleResampleN = static_cast<float>(pcmN) / 32767.0f;
      sampleTempoPhase = 0.0f;
      sampleResampleReady = true;
    }
  }

  float resampled = 0.0f;
  if (hasData && sampleResampleReady) {
    sampleTempoPhase += playbackStep;
    while (sampleTempoPhase >= 1.0f) {
      sampleTempoPhase -= 1.0f;
      sampleResampleP = sampleResampleA;
      sampleResampleA = sampleResampleB;
      sampleResampleB = sampleResampleN;
      int16_t nextPcm = 0;
      if (sampleRingPop(nextPcm)) {
        sampleResampleN = static_cast<float>(nextPcm) / 32767.0f;
      } else {
        hasData = false;
        break;
      }
    }
    if (hasData) {
      float frac = clampf(sampleTempoPhase, 0.0f, 1.0f);
      resampled = cubicHermite(sampleResampleP, sampleResampleA, sampleResampleB, sampleResampleN, frac);
      float fastNorm = (playbackStep > 1.0f)
          ? clampf((playbackStep - 1.0f) / (SAMPLE_SRC_STEP_MAX - 1.0f), 0.0f, 1.0f)
          : 0.0f;
      if (fastNorm > 0.0f) {
        float aaAlpha = SAMPLE_FAST_AA_ALPHA_BASE +
                        (SAMPLE_FAST_AA_ALPHA_MIN - SAMPLE_FAST_AA_ALPHA_BASE) * fastNorm;
        sampleFastAaState += (resampled - sampleFastAaState) * aaAlpha;
        float aaBlend = fastNorm * SAMPLE_FAST_AA_BLEND_MAX;
        resampled = resampled * (1.0f - aaBlend) + sampleFastAaState * aaBlend;
      } else {
        sampleFastAaState = resampled;
      }
    }
  }

  if (hasData) {
    samplePlaybackFadeGain = clampf(samplePlaybackFadeGain + SAMPLE_FADE_STEP, 0.0f, 1.0f);
    float target = resampled * samplePlaybackFadeGain;
    float fastNorm = (playbackStep > 1.0f)
      ? clampf((playbackStep - 1.0f) / (SAMPLE_SRC_STEP_MAX - 1.0f), 0.0f, 1.0f)
        : 0.0f;
    float slewMax = SAMPLE_OUTPUT_SLEW_MAX * (1.0f + fastNorm * (SAMPLE_OUTPUT_SLEW_FAST_MULT - 1.0f));
    float delta = target - samplePlaybackLastValue;
    delta = clampf(delta, -slewMax, slewMax);
    float slewed = samplePlaybackLastValue + delta;
    samplePlaybackLastValue += (slewed - samplePlaybackLastValue) * SAMPLE_OUTPUT_SMOOTH_ALPHA;
  } else {
    if (samplePlaybackFeeding) {
      // Evitar modulación/granulado: si hay underrun temporal, cerrar salida del
      // sample y esperar nuevo preroll antes de reanudar.
      sampleOutputEnabled = false;
      sampleResampleReady = false;
      samplePlaybackFadeGain = clampf(samplePlaybackFadeGain - 4.0f * SAMPLE_FADE_STEP, 0.0f, 1.0f);
      samplePlaybackLastValue *= SAMPLE_UNDERRUN_DECAY;
    } else {
      samplePlaybackFadeGain = clampf(samplePlaybackFadeGain - SAMPLE_FADE_STEP, 0.0f, 1.0f);
      samplePlaybackLastValue *= SAMPLE_UNDERRUN_DECAY;
      if (samplePlaybackFadeGain <= 0.0f) {
        samplePlaybackActive = false;
        sampleRingReadIndex = 0;
        sampleRingWriteIndex = 0;
        samplePlaybackLastValue = 0.0f;
        sampleDcX1 = 0.0f;
        sampleDcY1 = 0.0f;
        samplePostLp = 0.0f;
        sampleFastAaState = 0.0f;
        sampleResampleP = 0.0f;
        sampleResampleN = 0.0f;
        sampleResampleReady = false;
        return 0.0f;
      }
    }
  }

  // Limpieza dedicada del sample: DC-block para evitar offset; sin LP agresivo
  // para conservar timbre natural del WAV.
  float dcBlocked = samplePlaybackLastValue - sampleDcX1 + SAMPLE_DC_BLOCK_R * sampleDcY1;
  sampleDcX1 = samplePlaybackLastValue;
  sampleDcY1 = dcBlocked;
  float postLpAlpha = SAMPLE_POST_LP_ALPHA;
  if (playbackStep > 1.0f) {
    float fastNorm = clampf((playbackStep - 1.0f) / (SAMPLE_SRC_STEP_MAX - 1.0f), 0.0f, 1.0f);
    postLpAlpha = SAMPLE_POST_LP_ALPHA + (SAMPLE_POST_LP_ALPHA_FAST_MIN - SAMPLE_POST_LP_ALPHA) * fastNorm;
  }
  samplePostLp += (dcBlocked - samplePostLp) * postLpAlpha;
  return samplePostLp;
}

void setupI2S() {
  i2s_config_t i2sConfig = {};
  i2sConfig.mode = static_cast<i2s_mode_t>(I2S_MODE_MASTER | I2S_MODE_TX);
  i2sConfig.sample_rate = SAMPLE_RATE;
  i2sConfig.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  i2sConfig.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  i2sConfig.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  i2sConfig.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  i2sConfig.dma_buf_count = 24;
  i2sConfig.dma_buf_len = BUFFER_SIZE;
  i2sConfig.use_apll = false;
  i2sConfig.tx_desc_auto_clear = true;
  i2sConfig.fixed_mclk = 0;

  i2s_pin_config_t pinConfig = {};
  pinConfig.bck_io_num = I2S_BCK_PIN;
  pinConfig.ws_io_num = I2S_WS_PIN;
  pinConfig.data_out_num = I2S_DO_PIN;
  pinConfig.data_in_num = I2S_PIN_NO_CHANGE;

  i2s_driver_install(I2S_PORT, &i2sConfig, 0, nullptr);
  i2s_set_pin(I2S_PORT, &pinConfig);
  i2s_set_clk(I2S_PORT, SAMPLE_RATE, I2S_BITS_PER_SAMPLE_16BIT, I2S_CHANNEL_STEREO);
}

void setup() {
  Serial.begin(115200);
  if (SYNTH_DELAY_ENABLED) {
    delay(150);
  }
  analogReadResolution(12);
  analogSetPinAttenuation(MUX_SIG_PIN, ADC_11db);
  pinMode(MUX_S0_PIN, OUTPUT);
  pinMode(MUX_S1_PIN, OUTPUT);
  pinMode(MUX_S2_PIN, OUTPUT);
  pinMode(MUX_S3_PIN, OUTPUT);
  pinMode(BTN_RED_PIN, INPUT_PULLUP);
  pinMode(BTN_WHITE_PIN, INPUT_PULLUP);
  pinMode(BTN_BLUE_PIN, INPUT_PULLUP);
  pinMode(BTN_GREEN_PIN, INPUT_PULLUP);

  muxRawSmoothDelayTime = static_cast<float>(readMuxRaw(MUX_CH_DELAY_TIME));
  muxRawSmoothEnvRelease = static_cast<float>(readMuxRaw(MUX_CH_ENV_RELEASE));
  muxRawSmoothVcoBase = static_cast<float>(readMuxRaw(MUX_CH_VCO_BASE));
  muxRawSmoothFmDepth = static_cast<float>(readMuxRaw(MUX_CH_FM_DEPTH));
  muxRawSmoothLfoRate = static_cast<float>(readMuxRaw(MUX_CH_LFO_RATE));
  muxRawSmoothVcaLevel = static_cast<float>(readMuxRaw(MUX_CH_VCA_LEVEL));
  muxRawSmoothDelayFeedback = static_cast<float>(readMuxRaw(MUX_CH_DELAY_FEEDBACK));
  muxRawSmoothSampleLevel = static_cast<float>(readMuxRaw(MUX_CH_SAMPLE_LEVEL));
  muxRawSmoothSampleTempo = static_cast<float>(readMuxRaw(MUX_CH_SAMPLE_TEMPO));

  potDelayTimeNorm = normalizePot(muxRawSmoothDelayTime);
  potEnvReleaseNorm = normalizePot(muxRawSmoothEnvRelease);
  potVcoBaseNorm = normalizePot(muxRawSmoothVcoBase);
  potFmDepthNorm = normalizePot(muxRawSmoothFmDepth);
  potLfoRateNorm = normalizePot(muxRawSmoothLfoRate);
  potVcaLevel = normalizePot(muxRawSmoothVcaLevel);
  potDelayFeedbackNorm = normalizePot(muxRawSmoothDelayFeedback);
  potSampleLevelNorm = normalizePot(muxRawSmoothSampleLevel);
  potSampleTempoNorm = normalizePot(muxRawSmoothSampleTempo);

  smoothedDelayTimeNorm = potDelayTimeNorm;
  smoothedEnvReleaseNorm = potEnvReleaseNorm;
  smoothedVcoBaseNorm = potVcoBaseNorm;
  smoothedFmDepthNorm = potFmDepthNorm;
  smoothedLfoRateNorm = potLfoRateNorm;
  smoothedVcaLevel = mapVolumePotToLevel(potVcaLevel);
  smoothedDelayFeedbackNorm = potDelayFeedbackNorm;
  smoothedSampleLevelNorm = mapVolumePotToLevel(potSampleLevelNorm);
  smoothedSampleTempoNorm = potSampleTempoNorm;
  fmHzSmoothed = mapControlCurve(smoothedVcoBaseNorm, VCO_BASE_MIN_HZ, VCO_BASE_MAX_HZ, 2);

  setupI2S();
  sdInitialized = initSdCard();
  if (sdInitialized) {
    (void)prepareSampleMetadata();
  }
  xTaskCreatePinnedToCore(sampleStreamTask,
                          "sample_stream",
                          4096,
                          nullptr,
                          2,
                          &sampleStreamTaskHandle,
                          0);
  xTaskCreatePinnedToCore(controlScanTask,
                          "control_scan",
                          4096,
                          nullptr,
                          0,
                          &controlTaskHandle,
                          0);

  Serial.println("Synth_tone_test: VCV FM siren (I4=LFO Hz, I3=FM %, I2=VCO Hz, C0/S0=delay time, C6/S6=delay feedback, I5=volume, I7=sample level, I8=sample tempo, blue=waveform, white=auto/manual, red=trigger + long-press start-point, green=play SD WAV)");
  if (sdInitialized) {
    Serial.println("SD ready");
  } else {
    Serial.println("SD not ready");
  }
}

void loop() {
  int16_t audioBuffer[BUFFER_SIZE * 2];

  uint32_t now = millis();

  bool redReading = digitalRead(BTN_RED_PIN);
  if (redReading != redLastReading) {
    redLastReading = redReading;
    redLastChangeMs = now;
  }
  if ((now - redLastChangeMs) > DEBOUNCE_MS && redReading != redStableState) {
    redStableState = redReading;
    suppressControlUntilMs = now + BUTTON_CONTROL_SUPPRESS_MS;
    if (redStableState == LOW) {
      redPressedStartMs = now;
      redLongPressLatched = false;
    } else {
      if (redLongPressLatched) {
        (void)enqueueButtonEvent(ButtonEventType::CycleLfoStartPoint);
      }
      redLongPressLatched = false;
    }
  }
  if (redStableState == LOW && !redLongPressLatched && (now - redPressedStartMs >= RED_LONG_PRESS_MS)) {
    redLongPressLatched = true;
  }
  manualGateHeld = (redStableState == LOW);

  bool whiteReading = digitalRead(BTN_WHITE_PIN);
  if (whiteReading != whiteLastReading) {
    whiteLastReading = whiteReading;
    whiteLastChangeMs = now;
  }
  if ((now - whiteLastChangeMs) > DEBOUNCE_MS && whiteReading != whiteStableState) {
    whiteStableState = whiteReading;
    suppressControlUntilMs = now + BUTTON_CONTROL_SUPPRESS_MS;
    if (whiteStableState == LOW) {
      (void)enqueueButtonEvent(ButtonEventType::ToggleAutoMode);
    }
  }

  if (autoMode != autoModePrev) {
    if (autoMode) {
      envelopeStage = EnvelopeStage::Sustain;
      envelopeLevel = 1.0f;
      envelopeSustainSamples = 0;
    } else {
      // Al salir de AUTO, no cortar en seco: aplicar release segun I1/C1.
      envelopeStage = EnvelopeStage::Release;
      if (envelopeLevel < 0.001f) {
        envelopeLevel = 1.0f;
      }
      envelopeSustainSamples = 0;
    }
    autoModePrev = autoMode;
  }

  bool blueReading = digitalRead(BTN_BLUE_PIN);
  if (blueReading != blueLastReading) {
    blueLastReading = blueReading;
    blueLastChangeMs = now;
  }
  if ((now - blueLastChangeMs) > DEBOUNCE_MS && blueReading != blueStableState) {
    blueStableState = blueReading;
    suppressControlUntilMs = now + BUTTON_CONTROL_SUPPRESS_MS;
    if (blueStableState == LOW) {
      (void)enqueueButtonEvent(ButtonEventType::CycleWaveform);
    }
  }

  bool greenReading = digitalRead(BTN_GREEN_PIN);
  if (greenReading != greenLastReading) {
    greenLastReading = greenReading;
    greenLastChangeMs = now;
  }
  if ((now - greenLastChangeMs) > DEBOUNCE_MS && greenReading != greenStableState) {
    greenStableState = greenReading;
    suppressControlUntilMs = now + BUTTON_CONTROL_SUPPRESS_MS;
    if (greenStableState == LOW) {
      greenPressedStartMs = now;
      greenLongPressLatched = false;
    } else {
      if (greenLongPressLatched) {
        (void)enqueueButtonEvent(ButtonEventType::NextSample);
      } else {
        (void)enqueueButtonEvent(ButtonEventType::TriggerSample);
      }
      greenLongPressLatched = false;
    }
  }
  if (greenStableState == LOW && !greenLongPressLatched && (now - greenPressedStartMs >= GREEN_LONG_PRESS_MS)) {
    greenLongPressLatched = true;
  }

  // Aplicar cambios de botones en un punto seguro antes del render del bloque.
  processButtonEvents();

  // En modo manual, al presionar el trigger reiniciamos fase para que cada disparo
  // arranque desde el punto inicial predecible de cada forma de onda.
  bool manualTriggerPressed = (!autoMode && manualGateHeld && !manualGateHeldPrev);
  bool manualTriggerReleased = (!autoMode && !manualGateHeld && manualGateHeldPrev);
  if (manualTriggerPressed) {
    float startPhaseNorm = getLfoStartPhaseNorm(lfoWaveform, lfoStartPoint);
    lfoPhase = startPhaseNorm * TWO_PI;
    carrierPhase = 0.0f;
    vcoToneState = 0.0f;
    outputLpState = 0.0f;
    dcBlockX1 = 0.0f;
    dcBlockY1 = 0.0f;
    envelopeStage = EnvelopeStage::Attack;
    envelopeLevel = 0.0f;
    envelopeSustainSamples = 0;
  }
  if (manualTriggerReleased && envelopeStage != EnvelopeStage::Idle) {
    envelopeStage = EnvelopeStage::Release;
  }
  manualGateHeldPrev = manualGateHeld;

  portENTER_CRITICAL(&controlMux);
  float targetDelayTimeNorm = potDelayTimeNorm;
  float targetEnvReleaseNorm = potEnvReleaseNorm;
  float targetVcoBaseNorm = potVcoBaseNorm;
  float targetFmDepthNorm = potFmDepthNorm;
  float targetLfoRateNorm = potLfoRateNorm;
  float vcaPotNorm = potVcaLevel;
  float samplePotNorm = potSampleLevelNorm;
  float targetDelayFeedbackNorm = potDelayFeedbackNorm;
  float targetSampleTempoNorm = potSampleTempoNorm;
  portEXIT_CRITICAL(&controlMux);
  bool vcaHardMute = (vcaPotNorm <= VCA_HARD_MUTE_POT_NORM);
  bool sampleHardMute = (samplePotNorm <= VCA_HARD_MUTE_POT_NORM);
  static bool prevVcaHardMute = true;
  static bool prevSampleHardMute = true;
  if (vcaHardMute && !prevVcaHardMute) {
    clearSynthAudioState(true);
  }
  if (sampleHardMute && !prevSampleHardMute) {
    samplePlaybackLastValue = 0.0f;
    samplePlaybackFadeGain = 0.0f;
    sampleDcX1 = 0.0f;
    sampleDcY1 = 0.0f;
    samplePostLp = 0.0f;
    sampleFastAaState = 0.0f;
    sampleResampleP = 0.0f;
    sampleResampleN = 0.0f;
  }
  prevVcaHardMute = vcaHardMute;
  prevSampleHardMute = sampleHardMute;
  float targetVcaLevel = mapVolumePotToLevel(vcaPotNorm);
  float targetSampleLevelNorm = mapVolumePotToLevel(samplePotNorm);
  float targetGateLevel = (autoMode || envelopeStage != EnvelopeStage::Idle) ? 1.0f : 0.0f;
  bool delayBypassed = !SYNTH_DELAY_ENABLED ||
      targetDelayTimeNorm <= DELAY_OFF_TIME_NORM;
  static bool delayBypassedPrev = true;
  if (delayBypassed && !delayBypassedPrev) {
    clearDelayState();
  }
  delayBypassedPrev = delayBypassed;

  for (int i = 0; i < BUFFER_SIZE; ++i) {
    smoothedDelayTimeNorm = smoothParamAdaptive(smoothedDelayTimeNorm, targetDelayTimeNorm);
    smoothedEnvReleaseNorm = smoothParamAdaptive(smoothedEnvReleaseNorm, targetEnvReleaseNorm);
    smoothedVcoBaseNorm = smoothParamAdaptive(smoothedVcoBaseNorm, targetVcoBaseNorm);
    smoothedFmDepthNorm = smoothParamAdaptive(smoothedFmDepthNorm, targetFmDepthNorm);
    smoothedLfoRateNorm = smoothParamAdaptive(smoothedLfoRateNorm, targetLfoRateNorm);
    smoothedVcaLevel = smoothParamAdaptive(smoothedVcaLevel, targetVcaLevel);
    smoothedDelayFeedbackNorm = smoothParamAdaptive(smoothedDelayFeedbackNorm, targetDelayFeedbackNorm);
    smoothedSampleLevelNorm = smoothParamAdaptive(smoothedSampleLevelNorm, targetSampleLevelNorm);
    smoothedSampleTempoNorm = smoothParamAdaptive(smoothedSampleTempoNorm, targetSampleTempoNorm);
    gateLevel += (targetGateLevel - gateLevel) * GATE_SMOOTH_ALPHA;

    // Envelope para modo manual: al presionar trigger abre a ganancia plena y
    // al soltar cae segun release (I1/C1). AUTO queda siempre a nivel 1.
    if (autoMode) {
      envelopeLevel = 1.0f;
      envelopeStage = EnvelopeStage::Sustain;
      envelopeSustainSamples = 0;
    } else {
      float attackSamples = fmaxf(ENV_ATTACK_MS * SAMPLE_RATE / 1000.0f, 1.0f);
      float decaySamples = fmaxf(ENV_DECAY_MS * SAMPLE_RATE / 1000.0f, 1.0f);
      float releaseMs = mapControlCurve(smoothedEnvReleaseNorm, ENV_RELEASE_MIN_MS, ENV_RELEASE_MAX_MS, 3);
      float releaseSamples = fmaxf(releaseMs * SAMPLE_RATE / 1000.0f, 1.0f);

      switch (envelopeStage) {
        case EnvelopeStage::Attack:
          envelopeLevel += 1.0f / attackSamples;
          if (envelopeLevel >= 1.0f) {
            envelopeLevel = 1.0f;
            envelopeStage = EnvelopeStage::Decay;
          }
          break;
        case EnvelopeStage::Decay:
          envelopeLevel += (ENV_SUSTAIN_LEVEL - 1.0f) / decaySamples;
          if (envelopeLevel <= ENV_SUSTAIN_LEVEL) {
            envelopeLevel = ENV_SUSTAIN_LEVEL;
            envelopeStage = EnvelopeStage::Sustain;
            envelopeSustainSamples = 0;
          }
          break;
        case EnvelopeStage::Sustain:
          envelopeLevel = ENV_SUSTAIN_LEVEL;
          break;
        case EnvelopeStage::Release:
          envelopeLevel -= 1.0f / releaseSamples;
          if (envelopeLevel <= 0.0f) {
            envelopeLevel = 0.0f;
            envelopeStage = EnvelopeStage::Idle;
          }
          break;
        case EnvelopeStage::Idle:
        default:
          envelopeLevel = 0.0f;
          break;
      }
      envelopeLevel = clampf(envelopeLevel, 0.0f, 1.0f);
    }

    float currentVcoBaseHz = mapControlCurve(smoothedVcoBaseNorm, VCO_BASE_MIN_HZ, VCO_BASE_MAX_HZ, 2);
    float currentLfoRateHz = mapControlCurve(smoothedLfoRateNorm, LFO_RATE_MIN_HZ, LFO_RATE_MAX_HZ, 4);
    float currentFmDepth = clampf(smoothedFmDepthNorm, 0.0f, 1.0f);

    // LFO configurable (sierra descendente, seno o sierra ascendente) hacia FM del VCO.
    float lfoPhaseRad = static_cast<float>(lfoPhase);
    float lfoPhaseNorm = lfoPhaseRad / TWO_PI;
    float lfoValue = computeLfoValue(lfoPhaseNorm, lfoPhaseRad, lfoWaveform);
    float currentFmDepthHz = (VCO_BASE_MAX_HZ - currentVcoBaseHz) * currentFmDepth;
    float frequencyTarget = clampf(currentVcoBaseHz + (lfoValue + 1.0f) * 0.5f * currentFmDepthHz, VCO_BASE_MIN_HZ, VCO_BASE_MAX_HZ);
    fmHzSmoothed += (frequencyTarget - fmHzSmoothed) * FM_SLEW_ALPHA;
    float frequency = clampf(fmHzSmoothed, VCO_BASE_MIN_HZ, VCO_BASE_MAX_HZ);

    // Pulso con PolyBLEP + rolloff suave para un tono menos digital.
    float dutyPhase = carrierPhase / TWO_PI;
    float dt = frequency / SAMPLE_RATE;
    float rawSquare = (dutyPhase < DUTY_CYCLE) ? 1.0f : -1.0f;
    rawSquare += polyBlep(dutyPhase, dt);
    float fallPhase = dutyPhase - DUTY_CYCLE;
    if (fallPhase < 0.0f) {
      fallPhase += 1.0f;
    }
    rawSquare -= polyBlep(fallPhase, dt);
    vcoToneState += (rawSquare - vcoToneState) * VCO_TONE_ALPHA;
    float drySample = vcoToneState * OUTPUT_GAIN * gateLevel * envelopeLevel;

    // Delay de sirena opcional para pruebas A/B.
    float delayedSample = 0.0f;
    float synthSample = drySample;
    if (!delayBypassed) {
      float currentDelayMs = DELAY_TIME_MIN_MS + smoothedDelayTimeNorm * (DELAY_TIME_MS - DELAY_TIME_MIN_MS);
      float currentDelayFeedback = mapLinear(smoothedDelayFeedbackNorm, DELAY_FEEDBACK_MIN, DELAY_FEEDBACK_MAX);
      int currentDelaySamples = static_cast<int>(clampf(currentDelayMs * DELAY_SAMPLE_RATE / 1000.0f, 0.0f, static_cast<float>(DELAY_BUFFER_SAMPLES - 1)));
      if (currentDelaySamples > 0) {
        int readIndex = delayIndex - currentDelaySamples;
        if (readIndex < 0) {
          readIndex += DELAY_BUFFER_SAMPLES;
        }
        delayedSample = static_cast<float>(delayBuffer[readIndex]) / 32767.0f;
      }
      float wetSample = delayedSample * DELAY_WET_TRIM;
      synthSample = drySample + wetSample * DELAY_MIX;

      float feedbackInput = drySample * DELAY_INPUT_SEND + delayedSample * currentDelayFeedback;
      delayFeedbackFiltered += (feedbackInput - delayFeedbackFiltered) * DELAY_FEEDBACK_DARKEN_ALPHA;

      // Escritura del delay a tasa reducida para habilitar 5 s de retardo dentro de la RAM disponible.
      if (!vcaHardMute) {
        delayWritePhase += DELAY_SAMPLE_RATE;
        if (delayWritePhase >= SAMPLE_RATE) {
          delayWritePhase -= SAMPLE_RATE;
          delayBuffer[delayIndex] = static_cast<int16_t>(clampf(delayFeedbackFiltered, -1.0f, 1.0f) * 32767.0f);
          delayIndex = (delayIndex + 1) % DELAY_BUFFER_SAMPLES;
        }
      }
    }
    float sampleLevel = sampleHardMute ? 0.0f : smoothedSampleLevelNorm;
    if (sampleLevel <= 0.0002f) {
      sampleLevel = 0.0f;
    }
    float sdSample = getNextSamplePlaybackValue() * samplePlaybackGain * OUTPUT_GAIN * sampleLevel;

    // Ruta de sirena limpia: mantener linealidad y headroom.
    float dcBlocked = synthSample - dcBlockX1 + DC_BLOCK_R * dcBlockY1;
    dcBlockX1 = synthSample;
    dcBlockY1 = dcBlocked;
    outputLpState += (dcBlocked - outputLpState) * OUTPUT_LP_ALPHA;

    float synthOut = outputLpState * smoothedVcaLevel;
    synthOut *= MIX_PATH_TRIM;
    if (vcaHardMute || smoothedVcaLevel <= 0.0002f) {
      synthOut = 0.0f;
    }
    sdSample *= MIX_PATH_TRIM;
    float mixed = synthOut + sdSample;
    float mixedAbs = fabsf(mixed);
    if (mixedAbs > MIX_PEAK_GUARD) {
      mixed *= (MIX_PEAK_GUARD / mixedAbs);
    }
    mixed = clampf(mixed, -1.0f, 1.0f);

    int16_t pcm = static_cast<int16_t>(mixed * 32767.0f);
    audioBuffer[i * 2] = pcm;
    audioBuffer[i * 2 + 1] = pcm;

    carrierPhase += TWO_PI * frequency / SAMPLE_RATE;
    if (carrierPhase >= TWO_PI) {
      carrierPhase -= TWO_PI;
    }

    // Double evita que el incremento se pierda por precision a velocidades muy bajas.
    lfoPhase += static_cast<double>(TWO_PI * currentLfoRateHz / SAMPLE_RATE);
    if (lfoPhase >= TWO_PI) {
      lfoPhase -= TWO_PI;
    }
  }

  size_t bytesWritten = 0;
  i2s_write(I2S_PORT, audioBuffer, sizeof(audioBuffer), &bytesWritten, portMAX_DELAY);
}
