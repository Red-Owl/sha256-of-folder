
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <direct.h>
#include <shlobj.h>   // per SHGetFolderPathA
#include <unordered_map>
#include <string>
#include <vector>
#pragma comment(lib, "shell32.lib")

// OpenSSL
// #include <openssl/md5.h>
#include <openssl/evp.h>

#pragma comment(lib, "libcrypto.lib")

#define BUFFER_SIZE (10*1024*1024)   // 10 MB buffer
static char g_json_path[MAX_PATH] = { 0 };

#define HASH_HEX_LENGTH 64          // SHA-256 → 64 caratteri
#define HASH_DIGEST_LENGTH 32       // 256 bit = 32 byte

static FILE* g_json_file = NULL;
static int   g_first_entry = 1;
static char g_root_folder[MAX_PATH] = { 0 };   // ← aggiungi questa
static int g_serious_read_error = 0;           // ← aggiungi dopo le altre globali

struct HashInfo {
    std::string path;
    unsigned long long size;
};
static std::unordered_map<std::string, HashInfo> g_seen_hashes;
static bool g_easter_egg_found = false;



static void print_progress(const char* filename, unsigned long long done, unsigned long long total)
{
    if (total == 0) return;
    double perc = (double)done * 100.0 / total;
    printf("\r[%3.1f%%] %s", perc, filename);
    fflush(stdout);
}


static int compute_file_hash(const char* path, char hash_hex[HASH_HEX_LENGTH + 1], unsigned long long* size_out)
{
    FILE* f = NULL;
    if (fopen_s(&f, path, "rb") != 0 || !f) return 0;

    unsigned long long total = 0, processed = 0;
    unsigned char* buf = (unsigned char*)malloc(BUFFER_SIZE);
    if (!buf) { fclose(f); return 0; }

    struct _stat64 st;
    if (_stat64(path, &st) == 0) total = st.st_size;

    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    if (!ctx || !EVP_DigestInit_ex(ctx, EVP_sha256(), NULL)) {
        free(buf); fclose(f); EVP_MD_CTX_free(ctx); return 0;
    }

    while (!feof(f)) {
        size_t r = fread(buf, 1, BUFFER_SIZE, f);
        if (r > 0) {
            EVP_DigestUpdate(ctx, buf, r);
            processed += r;
            print_progress(strrchr(path, '\\') ? strrchr(path, '\\') + 1 : path, processed, total);
        }
    }
    free(buf);
    fclose(f);

    unsigned char digest[HASH_DIGEST_LENGTH];
    if (!EVP_DigestFinal_ex(ctx, digest, NULL)) {
        EVP_MD_CTX_free(ctx); return 0;
    }
    EVP_MD_CTX_free(ctx);

    for (int i = 0; i < HASH_DIGEST_LENGTH; i++)
        sprintf_s(hash_hex + i * 2, 3, "%02x", digest[i]);
    hash_hex[HASH_HEX_LENGTH] = 0;

    if (size_out) *size_out = total;
    return 1;
}


int generate_recursive(const char* folder)
{
    WIN32_FIND_DATAA fd;
    HANDLE hFind;
    char search[MAX_PATH];
    sprintf_s(search, "%s\\*.*", folder);

    hFind = FindFirstFileA(search, &fd);
    if (hFind == INVALID_HANDLE_VALUE) return 0;

    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
            char subdir[MAX_PATH];
            sprintf_s(subdir, "%s\\%s", folder, fd.cFileName);
            generate_recursive(subdir);
            continue;
        }

        char fullpath[MAX_PATH];
        sprintf_s(fullpath, "%s\\%s", folder, fd.cFileName);

        // Salta il file JSON
        const char* json_name = strrchr(g_json_path, '\\');
        json_name = json_name ? json_name + 1 : g_json_path;
        if (_stricmp(fd.cFileName, json_name) == 0) continue;

        char hash_hex[65] = { 0 };
        unsigned long long size = 0;

        printf("\nHashing: %-60s ", fullpath);
        fflush(stdout);

        if (!compute_file_hash(fullpath, hash_hex, &size)) {
            // ERRORE GRAVE DI LETTURA
            g_serious_read_error = 1;
            printf("\033[31mERRORE GRAVE LETTURA DISCO\033[0m\n");

            const char* rel_path = fullpath + strlen(g_root_folder) + 1;

            if (!g_first_entry) fprintf(g_json_file, ",\n");
            fprintf(g_json_file,
                "  {\"file\":\"%s\",\"sha256\":\"READ_ERROR_DISK_FAILURE\",\"size\":0,\"error\":\"cannot_read_file\"}",
                rel_path);
            fflush(g_json_file);  // ← salva subito
            g_first_entry = 0;
            continue;
        }

        // Successo → scrivi e flusha
// SUCCESSO: hash calcolato correttamente
        const char* rel_path = fullpath + strlen(g_root_folder) + 1;
        std::string hash_str = hash_hex;

        // EASTER EGG: controlla se questo hash è già stato visto con dimensione diversa
        auto it = g_seen_hashes.find(hash_str);
        if (it != g_seen_hashes.end() && it->second.size != size) {
            if (!g_easter_egg_found) {
                printf("\n\n\033[33m┌────────────────────────────────────────────────────────────┐\033[0m\n");
                printf("\033[33m│                  C'È UN UOVO DI PASQUA!!!                  │\033[0m\n");
                printf("\033[33m│   SHA-256 COLLISION TROVATA (1 su 10⁷⁷ probabilità!)       │\033[0m\n");
                printf("\033[33m└────────────────────────────────────────────────────────────┘\033[0m\n\n");
                g_easter_egg_found = true;
            }

            printf("\033[35mCOLLISIONE SHA-256!\033[0m\n");
            printf("   Hash: %s\n", hash_hex);
            printf("   File 1: %s (size: %llu)\n", it->second.path.c_str(), it->second.size);
            printf("   File 2: %s (size: %llu)\n\n", rel_path, size);
        }

        // Salva questo hash (sovrascrive se stesso, va bene)
        g_seen_hashes[hash_str] = { rel_path, size };

        // Scrivi nel JSON
        if (!g_first_entry) fprintf(g_json_file, ",\n");
        fprintf(g_json_file, "  {\"file\":\"%s\",\"sha256\":\"%s\",\"size\":%llu}",
            rel_path, hash_hex, size);
        fflush(g_json_file);
        g_first_entry = 0;

        printf("\033[32mOK\033[0m");

    } while (FindNextFileA(hFind, &fd));

    FindClose(hFind);
    return 0;
}

int generate(const char* folder, char* out_json_path, size_t out_size)
{
    char clean_folder[MAX_PATH];
    strcpy_s(clean_folder, folder);
    size_t len = strlen(clean_folder);
    if (len > 0 && clean_folder[len - 1] == '\\') clean_folder[len - 1] = 0;

    // Salva globalmente il percorso del JSON
    strcpy_s(g_json_path, out_json_path);

    FILE* json = NULL;
    if (fopen_s(&json, out_json_path, "w") != 0 || !json) {
        char desktop[MAX_PATH];
        SHGetFolderPathA(NULL, CSIDL_DESKTOP, NULL, 0, desktop);
        const char* folder_name = strrchr(clean_folder, '\\');
        folder_name = folder_name ? folder_name + 1 : clean_folder;
        sprintf_s(out_json_path, out_size, "%s\\sha256_of_%s.json", desktop, folder_name);
        strcpy_s(g_json_path, out_json_path);  // aggiorna globale
        printf("Permessi negati, salvo su Desktop:\n%s\n", out_json_path);
        if (fopen_s(&json, out_json_path, "w") != 0 || !json) {
            printf("Impossibile creare JSON!\n");
            return 1;
        }
    }
    // Variabili globali per la ricorsione
    // static FILE* g_json_file = NULL;
    // static int   g_first_entry = 1;
    g_json_file = json;
    g_first_entry = 1;

    fprintf(json, "[\n");
    generate_recursive(clean_folder);
    fprintf(json, "\n]\n");
    fclose(json);

    if (g_easter_egg_found) {
        printf("\n\033[33m✨ SHA-256 COLLISION RILEVATA! Sei tra i pochissimi al mondo! ✨\033[0m\n");
        printf("   → Hai appena trovato una collisione crittografica reale.\n");
        printf("   → Contatta un crittografo: potresti vincere un premio o entrare nella storia!\n\n");
    }

    g_seen_hashes.clear();  // libera memoria

    if (g_serious_read_error) {
        printf("\n\n\033[31mATTENZIONE: RILEVATI ERRORI GRAVI DI LETTURA DISCO\033[0m\n");
        printf("→ Alcuni file non sono stati letti (settore danneggiato, cavo, disco in crash)\n");
        printf("→ Questi sono segnalati nel JSON con \"sha256\":\"READ_ERROR_DISK_FAILURE\"\n");
    }
    else {
        printf("\n\n\033[32mTutti i file elaborati correttamente.\033[0m\n");
    }

    printf("JSON salvato (aggiornato in tempo reale): %s\n", out_json_path);
}
// ======================== VERIFY ========================

int verify(const char* folder, const char* json_path)
{
    FILE* f = NULL;
    if (fopen_s(&f, json_path, "rb") != 0 || !f) {
        printf("Impossibile aprire il file JSON: %s\n", json_path);
        return 1;
    }

    fseek(f, 0, SEEK_END);
    long file_size = ftell(f);
    if (file_size <= 0 || file_size > 50 * 1024 * 1024) {
        fclose(f);
        printf("File JSON troppo grande o corrotto.\n");
        return 1;
    }
    fseek(f, 0, SEEK_SET);

    char* json_content = (char*)malloc((size_t)file_size + 1);
    if (!json_content) { fclose(f); printf("Memoria insufficiente\n"); return 1; }

    size_t read_bytes = fread(json_content, 1, (size_t)file_size, f);
    fclose(f);
    if (read_bytes != (size_t)file_size) {
        free(json_content);
        printf("Errore lettura JSON\n");
        return 1;
    }
    json_content[file_size] = 0;

    int missing = 0, corrupted = 0, disk_error = 0;
    char* pos = json_content;

    printf("Inizio verifica integrita' (anche tra anni)...\n\n");

    while (1) {
        pos = strstr(pos, "{\"file\":\"");
        if (!pos) break;
        pos += 9;

        char* end_quote = strchr(pos, '"');
        if (!end_quote) break;
        *end_quote = 0;
        char rel_path[512];
        strcpy_s(rel_path, pos);
        *end_quote = '"';
        pos = end_quote + 1;

        pos = strstr(pos, "\"sha256\":\"");
        if (!pos) break;
        pos += 10;

        char expected_hash[65] = { 0 };
        strncpy_s(expected_hash, pos, 64);
        pos += 64;

        // Ricostruisci percorso completo
        char fullpath[MAX_PATH];
        sprintf_s(fullpath, "%s\\%s", folder, rel_path);

        char current_hash[65] = { 0 };

        printf("%-60s ", rel_path);

        // Tenta lettura
        if (!compute_file_hash(fullpath, current_hash, NULL)) {
            // Qui dentro compute_file_hash fallisce solo se fopen/fread falliscono
            // → ERRORE GRAVE DI LETTURA DISCO
            printf("\033[31mERRORE LETTURA DISCO\033[0m\n");
            disk_error++;
            continue;
        }

        // File letto → controlla hash
        if (_stricmp(current_hash, expected_hash) == 0) {
            printf("\033[32mOK\033[0m\n");
        }
        else {
            printf("\033[33mCORROTTO\033[0m (hash diverso)\n");
            corrupted++;
        }
    }

    free(json_content);

    printf("\n=== VERIFICA COMPLETATA ===\n");
    if (missing + corrupted + disk_error == 0) {
        printf("\033[32mTUTTI I FILE SONO INTEGRI E LETTURA OK!\033[0m\n");
    }
    else {
        if (disk_error) {
            printf("\033[31mATTENZIONE: %d file con ERRORE GRAVE DI LETTURA DISCO!\033[0m\n", disk_error);
            printf("   → Settori danneggiati, cavo, disco in crash o supporto deteriorato\n");
        }
        if (corrupted) printf("\033[33m%d file corrotti (contenuto modificato)\033[0m\n", corrupted);
        if (missing)   printf("\033[35m%d file mancanti\033[0m\n", missing);

        printf("\nPremi INVIO per uscire...");
        getchar();
    }
    return (disk_error || corrupted || missing) ? 1 : 0;
}

int main(int argc, char* argv[])
{
    if (argc != 3) {
        printf("Uso: sha256folder.exe <cartella> generate|verify\n");
        return 1;
    }

    char* folder = argv[1];
    const char* mode = argv[2];
    char json_path[MAX_PATH];
    // Costruisci percorso teorico
    // char* folder_name = strrchr(folder, '\\');
    // folder_name = folder_name ? folder_name + 1 : (char*)folder;

    
    char* folder_name = strrchr(folder, '\\');
    folder_name = folder_name ? folder_name + 1 : (char*)folder;
    sprintf_s(json_path, "%s\\sha256_of_%s.json", folder, folder_name);

    if (_stricmp(mode, "generate") == 0) {
        return generate(folder, json_path, sizeof(json_path));
    }
    else if (_stricmp(mode, "verify") == 0 || _stricmp(mode, "verivy") == 0) {  // ← accetta anche errore di battitura
        // Prima cerca nella cartella originale
        FILE* test = NULL;
        if (fopen_s(&test, json_path, "rb") == 0 && test) {
            fclose(test);
            printf("Trovato JSON nella cartella originale.\n");
        }
        else {
            // Secondo tentativo: Desktop
            char desktop[MAX_PATH];
            SHGetFolderPathA(NULL, CSIDL_DESKTOP, NULL, 0, desktop);
            sprintf_s(json_path, "%s\\sha256_of_%s.json", desktop, folder_name);

            if (fopen_s(&test, json_path, "rb") != 0 || !test) {
                printf("JSON non trovato!\n");
                printf("Controlla:\n");
                printf("  - %s\\sha256_of_%s.json\n", folder, folder_name);
                printf("  - %s\\sha256_of_%s.json (Desktop)\n", desktop, folder_name);
                printf("\nPremi INVIO per uscire...");
                getchar();
                return 1;
            }
            fclose(test);
            printf("JSON trovato sul Desktop.\n");
        }

        printf("Avvio verifica dei file...\n\n");
        return verify(folder, json_path);
    }
    else {
        printf("Comando sconosciuto: %s (usa generate o verify)\n", mode);
        return 1;
    }
}





