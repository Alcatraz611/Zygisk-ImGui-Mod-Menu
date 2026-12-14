//
// Zygisk-ImGui-Mod-Menu - Oxide Survival Island ESP
//
#define targetLibName OBFUSCATE("libil2cpp.so")

#include <jni.h>
#include <sys/system_properties.h>
#include <sys/mman.h>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <unistd.h>
#include <mutex>

#include "KittyMemory/MemoryPatch.h"
#include "Includes/Dobby/dobby.h"
#include "Includes/Utils.h"
#include "Includes/ImGui.h"

// ========== RVA'LAR (libil2cpp.so tabanına eklenecek) ==========
#define RVA_FIND_GO_TAG        0xCA5DE62   // GameObject.FindGameObjectWithTag(string)
#define RVA_GO_GET_TRANSFORM   0xCA5EC97   // GameObject.get_transform()
#define RVA_TRANSFORM_GET_POS  0xCA7117D   // Transform.get_position()
#define RVA_CAMERA_GET_MAIN    0xC9ED5D4   // Camera.get_main() (static)
#define RVA_CAMERA_W2S         0xC9ECB63   // Camera.WorldToScreenPoint(Vector3)
#define RVA_BASE_CHAR_UPDATE   0x651D6DF   // BaseCharacterController.Update()

struct Vector3 { float x, y, z; };

static char *game_package_name = "com.catsbit.oxidesurvivalisland";
static char *game_data_dir = nullptr;

// ESP verileri (Update hook -> ImGui thread)
static std::mutex g_esp_mtx;
static float g_esp_sx = 0, g_esp_sy = 0, g_esp_sz = 0;
static bool g_esp_valid = false;

// IL2CPP string oluşturucu
struct Il2CppString {
    void* klass;
    void* monitor;
    int32_t length;
    uint16_t chars[1];
};
static Il2CppString* makeIl2CppString(const char* str) {
    int len = (int)strlen(str);
    Il2CppString* s = (Il2CppString*)calloc(1, sizeof(Il2CppString) + len * 2 + 2);
    if (!s) return nullptr;
    s->klass = nullptr;
    s->monitor = nullptr;
    s->length = len;
    for (int i = 0; i < len; i++) s->chars[i] = (uint16_t)(unsigned char)str[i];
    s->chars[len] = 0;
    return s;
}

typedef void* (*FindGOFn)(void* tag, const void* method);
typedef void* (*GetTransformFn)(void* go, const void* method);
typedef Vector3 (*GetPosFn)(void* trans, const void* method);
typedef void* (*GetMainCamFn)(const void* method);
typedef Vector3 (*W2SFn)(void* cam, Vector3 pos, const void* method);
typedef void  (*UpdateFn)(void* self, const void* method);

static uintptr_t g_base = 0;
static UpdateFn orig_Update = nullptr;
static Il2CppString* g_playerTag = nullptr;
static int g_tick = 0;

// Unity ana thread'inde her frame çağrılır
static void my_Update(void* self, const void* method) {
    if (orig_Update) orig_Update(self, method);

    if (!g_base) return;
    if ((g_tick++ % 2) != 0) return; // her 2 frame'de bir hesapla (performans)

    if (!g_playerTag) g_playerTag = makeIl2CppString("Player");
    if (!g_playerTag) return;

    FindGOFn findGO = (FindGOFn)(g_base + RVA_FIND_GO_TAG);
    GetTransformFn getTrans = (GetTransformFn)(g_base + RVA_GO_GET_TRANSFORM);
    GetPosFn getPos = (GetPosFn)(g_base + RVA_TRANSFORM_GET_POS);
    GetMainCamFn getCam = (GetMainCamFn)(g_base + RVA_CAMERA_GET_MAIN);
    W2SFn w2s = (W2SFn)(g_base + RVA_CAMERA_W2S);

    void* go = findGO(g_playerTag, nullptr);
    if (!go) { std::lock_guard<std::mutex> lk(g_esp_mtx); g_esp_valid = false; return; }

    void* trans = getTrans(go, nullptr);
    if (!trans) { std::lock_guard<std::mutex> lk(g_esp_mtx); g_esp_valid = false; return; }

    Vector3 pos = getPos(trans, nullptr);
    void* cam = getCam(nullptr);
    if (!cam) { std::lock_guard<std::mutex> lk(g_esp_mtx); g_esp_valid = false; return; }

    Vector3 sp = w2s(cam, pos, nullptr);

    std::lock_guard<std::mutex> lk(g_esp_mtx);
    g_esp_sx = sp.x;
    g_esp_sy = sp.y;
    g_esp_sz = sp.z;
    g_esp_valid = (sp.z > 0.0f);
}

// ImGui thread'inde çağrılır
void drawMenu() {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImGuiIO& io = ImGui::GetIO();
    int sh = (int)io.DisplaySize.y;

    float sx, sy, sz;
    bool valid;
    {
        std::lock_guard<std::mutex> lk(g_esp_mtx);
        sx = g_esp_sx; sy = g_esp_sy; sz = g_esp_sz;
        valid = g_esp_valid;
    }

    if (valid) {
        float x = sx;
        float y = (float)sh - sy;
        float w = 40.0f, h = 80.0f;
        dl->AddRect(ImVec2(x - w/2, y - h), ImVec2(x + w/2, y),
                    IM_COL32(255, 0, 0, 255), 0.0f, 0, 2.0f);
        char buf[64];
        snprintf(buf, sizeof(buf), "%.1fm", sz);
        dl->AddText(ImVec2(x - 20, y - h - 18), IM_COL32(255, 255, 0, 255), buf);
    }

    ImGui::ShowDemoWindow(); // şablonun boş menü penceresi
}

int isGame(JNIEnv *env, jstring appDataDir) {
    if (!appDataDir) return 0;
    const char *app_data_dir = env->GetStringUTFChars(appDataDir, nullptr);
    static char package_name[256];
    if (sscanf(app_data_dir, OBFUSCATE("/data/%*[^/]/%d/%s"), 0, package_name) != 2) {
        if (sscanf(app_data_dir, OBFUSCATE("/data/%*[^/]/%s"), package_name) != 1) {
            package_name[0] = '\0';
            LOGW(OBFUSCATE("can't parse %s"), app_data_dir);
            return 0;
        }
    }
    if (strcmp(package_name, game_package_name) == 0) {
        LOGI(OBFUSCATE("detect game: %s"), package_name);
        game_data_dir = new char[strlen(app_data_dir) + 1];
        strcpy(game_data_dir, app_data_dir);
        env->ReleaseStringUTFChars(appDataDir, app_data_dir);
        return 1;
    } else {
        env->ReleaseStringUTFChars(appDataDir, app_data_dir);
        return 0;
    }
}

void *hack_thread(void *) {
    LOGI(OBFUSCATE("hack thread: %d"), gettid());
    initModMenu((void *)drawMenu);

    do {
        LOGI(OBFUSCATE("Trying to find lib... PID: %d"), getpid());
        sleep(1);
    } while (!isLibraryLoaded(targetLibName));

    g_base = (uintptr_t)getBaseAddress(targetLibName);
    LOGI(OBFUSCATE("%s loaded, base=0x%lx"), (const char *) targetLibName, (unsigned long)g_base);

    // Update hook'u kur
    void* updateAddr = (void*)(g_base + RVA_BASE_CHAR_UPDATE);
    LOGI(OBFUSCATE("Hooking Update at 0x%lx"), (unsigned long)updateAddr);
    int r = DobbyHook(updateAddr, (void*)my_Update, (void**)&orig_Update);
    LOGI(OBFUSCATE("DobbyHook result: %d"), r);

    LOGI(OBFUSCATE("Done"));
    return nullptr;
}
