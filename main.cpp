#include <mod/amlmod.h>
#include <android/log.h>
#include <dlfcn.h>
#include <sys/stat.h>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>

MYMOD(net.user.countersteer, CounterSteer, 2.2, User)
NEEDGAME(com.rockstargames.gtasa)

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "CounterSteer", __VA_ARGS__)

// Offset GTA SA 2.10 arm64 (dari disassembly libGTASA.so)
constexpr int OFF_MATRIX = 0x18;   // CMatrix*
constexpr int OFF_SPEED  = 0x68;   // CVector m_vecMoveSpeed
constexpr int OFF_STEER  = 0x600;  // float sudut setir (radian, + = kiri)

struct Config {
    int   enabled  = 1;
    float strength = 1.0f;   // 0..1.5
    float maxAngle = 55.0f;  // derajat
    float inputScale = 1.2f; // kekuatan input setir pemain
    float steerSpeed = 10.0f;// kecepatan putaran setir
    float stability  = 0.15f;// peredam biar tidak gampang muter
    float deadZone = 1.0f;   // derajat
    float minSpeed = 10.0f;  // km/jam
    float smooth   = 14.0f;   // makin besar makin responsif
    int   invert   = 0;
} cfg;

static char   iniPath[512];
static char   logPath[512];
static time_t iniTime = 0;
static float  assist  = 0.0f;
static float  input   = 0.0f;
static float  prevX = 0.0f, prevY = 0.0f, yawRate = 0.0f;
static void*  lastCar = nullptr;

static void*  (*FindPlayerVehicle)(int, bool);
static float* timeStep;

static void Log(const char* text) {
    FILE* f = fopen(logPath, "a");
    if (!f) return;
    fprintf(f, "%s\n", text);
    fclose(f);
}

static void SaveDefault() {
    FILE* f = fopen(iniPath, "w");
    if (!f) return;
    fprintf(f,
        "Enabled=1\n"
        "; counter steer otomatis (0.0 - 1.5)\nStrength=1.0\n"
        "; sudut roda maksimal (derajat)\nMaxAngle=55\n"
        "; kekuatan setir pemain\nInputScale=1.2\n"
        "; kecepatan putaran setir\nSteerSpeed=10\n"
        "; anti muter, 0 = mati\nStability=0.15\n"
        "DeadZone=1\nMinSpeed=10\nSmooth=14\n"
        "; isi 1 kalau arah counter steer terbalik\nInvert=0\n");
    fclose(f);
}

static float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static void LoadConfig() {
    struct stat st;
    if (stat(iniPath, &st) != 0) { SaveDefault(); return; }
    if (st.st_mtime == iniTime) return;
    iniTime = st.st_mtime;
    FILE* f = fopen(iniPath, "r");
    if (!f) return;
    char line[128], key[32];
    float v;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, " %31[A-Za-z] = %f", key, &v) != 2 || !std::isfinite(v)) continue;
        if      (!strcmp(key, "Enabled"))  cfg.enabled  = (int)v;
        else if (!strcmp(key, "Strength")) cfg.strength = Clamp(v, 0, 1.5f);
        else if (!strcmp(key, "MaxAngle")) cfg.maxAngle = Clamp(v, 10, 70);
        else if (!strcmp(key, "InputScale")) cfg.inputScale = Clamp(v, 0.5f, 2);
        else if (!strcmp(key, "SteerSpeed")) cfg.steerSpeed = Clamp(v, 1, 50);
        else if (!strcmp(key, "Stability"))  cfg.stability  = Clamp(v, 0, 0.5f);
        else if (!strcmp(key, "DeadZone")) cfg.deadZone = Clamp(v, 0, 45);
        else if (!strcmp(key, "MinSpeed")) cfg.minSpeed = Clamp(v, 0, 200);
        else if (!strcmp(key, "Smooth"))   cfg.smooth   = Clamp(v, 1, 50);
        else if (!strcmp(key, "Invert"))   cfg.invert   = (int)v;
    }
    fclose(f);
}

static void (*ProcessControlInputs_o)(void*, unsigned char);
static void ProcessControlInputs_h(void* self, unsigned char pad) {
    ProcessControlInputs_o(self, pad);
    if (FindPlayerVehicle(-1, false) != self) return;

    static int frame = 0;
    if (++frame >= 120) { frame = 0; LoadConfig(); }
    if (self != lastCar) { lastCar = self; assist = input = yawRate = prevX = prevY = 0.0f; }
    if (!cfg.enabled) { assist = 0.0f; return; }

    char* car = (char*)self;
    const float* m = *(const float**)(car + OFF_MATRIX);
    if (!m) return;
    const float* v = (const float*)(car + OFF_SPEED);
    float side = v[0]*m[0] + v[1]*m[1] + v[2]*m[2];   // ke kanan
    float fwd  = v[0]*m[4] + v[1]*m[5] + v[2]*m[6];   // ke depan
    float kmh  = std::sqrt(side*side + fwd*fwd) * 180.0f;

    const float D2R = 0.01745329f;
    float target = 0.0f;
    float dt = Clamp(*timeStep / 50.0f, 0.0f, 0.1f);

    // kecepatan putar mobil (+ = ke kiri)
    if (dt > 0.0f && (prevX != 0.0f || prevY != 0.0f)) {
        float yaw = std::atan2(prevX*m[5] - prevY*m[4], prevX*m[4] + prevY*m[5]) / dt;
        yawRate += (yaw - yawRate) * 0.3f;
    }
    prevX = m[4]; prevY = m[5];
    if (kmh >= cfg.minSpeed && fwd > 0.0f) {          // tidak aktif saat mundur
        float slip = std::atan2(side, fwd);
        float mag  = std::fabs(slip) - cfg.deadZone * D2R;
        if (mag > 0.0f) {
            // velocity ke kanan -> roda diarahkan ke kanan (negatif)
            target = -std::copysign(mag, slip) * cfg.strength;
            if (cfg.invert) target = -target;
            target -= yawRate * cfg.stability;
        }
    }

    assist += (target - assist) * (1.0f - std::exp(-cfg.smooth * dt));

    float* steer = (float*)(car + OFF_STEER);
    float before = *steer;
    input += (before * cfg.inputScale - input) * (1.0f - std::exp(-cfg.steerSpeed * dt));
    float limit = cfg.maxAngle * D2R;
    if (kmh >= cfg.minSpeed && fwd > 0.0f) *steer = Clamp(input + assist, -limit, limit);

    static int tick = 0;
    if (++tick >= 60 && kmh > 10.0f) {
        tick = 0;
        char t[160];
        snprintf(t, sizeof(t), "kmh=%.0f selip=%.1f setir_asli=%.1f setir_baru=%.1f",
                 kmh, std::atan2(side, fwd) / D2R, before / D2R, *steer / D2R);
        Log(t);
    }
}

#define CFG_DIR "/storage/emulated/0/Android_unprotected/data/com.rockstargames.gtasa/configs"

ON_MOD_LOAD() {
    // tulis ini + log paling awal, supaya ketahuan plugin termuat atau tidak
    mkdir(CFG_DIR, 0775);
    snprintf(iniPath, sizeof(iniPath), "%s/CounterSteerCarX.ini", CFG_DIR);
    snprintf(logPath, sizeof(logPath), "%s/CounterSteer.log", CFG_DIR);
    remove(logPath);
    Log("plugin v2.2 dimuat");
    LoadConfig();

    void* game = dlopen("libGTASA.so", RTLD_NOW);
    if (!game) { Log("libGTASA.so tidak ketemu"); return; }

    FindPlayerVehicle = (void*(*)(int, bool))dlsym(game, "_Z17FindPlayerVehicleib");
    timeStep = (float*)dlsym(game, "_ZN6CTimer12ms_fTimeStepE");
    void* target = dlsym(game, "_ZN11CAutomobile20ProcessControlInputsEh");
    if (!FindPlayerVehicle || !timeStep || !target) { Log("Simbol tidak ketemu"); return; }

    aml->Hook(target, (void*)ProcessControlInputs_h, (void**)&ProcessControlInputs_o);
    LOGI("aktif");
    Log("plugin v2.2 aktif, hook terpasang");
}
