
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <direct.h>
#include <shlobj.h>   // per SHGetFolderPathA
#pragma comment(lib, "shell32.lib")

// OpenSSL
// #include <openssl/md5.h>
#include <openssl/evp.h>

#pragma comment(lib, "libcrypto.lib")

#define BUFFER_SIZE (10*1024*1024)   // 10 MB buffer


#define HASH_HEX_LENGTH 64          // SHA-256 → 64 caratteri
#define HASH_DIGEST_LENGTH 32       // 256 bit = 32 byte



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




// ======================== GENERATE ========================
int generate(const char* folder, char* out_json_path, size_t out_size)
{
    WIN32_FIND_DATAA fd;
    HANDLE hFind;
    char search[MAX_PATH];
    sprintf_s(search, "%s\\*.*", folder);

    hFind = FindFirstFileA(search, &fd);
    if (hFind == INVALID_HANDLE_VALUE) {
        printf("Cartella non trovata\n");
        return 1;
    }

    const char* preferred_json_path = out_json_path;           // ← aggiunto
    strcpy_s(out_json_path, out_size, preferred_json_path);    // percorso iniziale

    FILE* json = NULL;
    errno_t err = fopen_s(&json, preferred_json_path, "w");

    if (err != 0 || json == NULL) {
        // Fallback Desktop
        char desktop[MAX_PATH];
        SHGetFolderPathA(NULL, CSIDL_DESKTOP, NULL, 0, desktop);
        const char* folder_name = strrchr(folder, '\\');
        folder_name = folder_name ? folder_name + 1 : folder;

        sprintf_s(out_json_path, out_size, "%s\\sha256_of_%s.json", desktop, folder_name);
        printf("Permesso negato nella cartella originale → salvo su Desktop:\n%s\n", out_json_path);

        if (fopen_s(&json, out_json_path, "w") != 0 || json == NULL) {
            printf("Impossibile creare il JSON nemmeno sul Desktop!\n");
            FindClose(hFind);
            return 1;
        }
    }

    fprintf(json, "[\n");
    int first = 1;

    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (fd.cFileName[0] == '.') continue;

        char fullpath[MAX_PATH];
        sprintf_s(fullpath, "%s\\%s", folder, fd.cFileName);

        // salta il file JSON stesso
        const char* json_name = strrchr(out_json_path, '\\');
        json_name = json_name ? json_name + 1 : out_json_path;
        if (_stricmp(fd.cFileName, json_name) == 0) continue;

        char hash_hex[HASH_HEX_LENGTH + 1] = { 0 };   // 65 byte
        unsigned long long size = 0;

        printf("\nCalcolo: %s ", fd.cFileName);
        if (!compute_file_hash(fullpath, hash_hex, &size)) {
            printf("→ ERRORE lettura\n");
            continue;
        }

        if (!first) fprintf(json, ",\n");
        fprintf(json, "  {\"file\":\"%s\",\"sha256\":\"%s\",\"size\":%llu}",
            fd.cFileName, hash_hex, size);
        first = 0;

    } while (FindNextFileA(hFind, &fd));

    fprintf(json, "\n]\n");
    fclose(json);
    FindClose(hFind);
    printf("\n\nJSON creato correttamente: %s\n", out_json_path);
    return 0;
}


// ======================== VERIFY ========================


int verify(const char* folder, const char* json_path)
{
    // Carica tutto il JSON
    char* json_content = NULL;
    long json_size = 0;

    FILE* f = NULL;
    if (fopen_s(&f, json_path, "rb") != 0 || !f) {
        printf("Impossibile aprire JSON per verifica\n");
        return 1;
    }
    fseek(f, 0, SEEK_END);
    json_size = ftell(f);
    fseek(f, 0, SEEK_SET);
    json_content = (char*)malloc(json_size + 1);
    if (!json_content) { fclose(f); return 1; }
    fread(json_content, 1, json_size, f);
    json_content[json_size] = 0;
    fclose(f);

    int errors = 0;
    char* pos = json_content;

    printf("Inizio verifica...\n\n");

    while (1) {
        // Cerca {"file":"
        pos = strstr(pos, "{\"file\":\"");
        if (!pos) break;
        pos += 9;

        // Estrai nome file
        char* end_quote = strchr(pos, '"');
        if (!end_quote) break;
        *end_quote = 0;
        char filename[260];
        strcpy_s(filename, pos);
        *end_quote = '"';
        pos = end_quote + 1;

        // Cerca "sha256":"
        pos = strstr(pos, "\"sha256\":\"");
        if (!pos) break;
        pos += 10;

        // Estrai MD5 atteso (32 caratteri)
        char expected_hash[HASH_HEX_LENGTH + 1] = { 0 };
        strncpy_s(expected_hash, pos, 32);

        // Vai oltre l'MD5
        pos += 32;

        // Costruisci percorso completo
        char fullpath[MAX_PATH];
        sprintf_s(fullpath, "%s\\%s", folder, filename);

        // Calcola MD5 attuale
        char current_hash[HASH_HEX_LENGTH + 1] = { 0 };
        unsigned long long dummy = 0;
        printf("Verifica: %-50s ", filename);
        fflush(stdout);

        if (!compute_file_hash(fullpath, current_hash, &dummy)) {
            printf("-> FILE MANCANTE\n");
            errors++;
            continue;
        }

        if (strncpy_s(expected_hash, pos, HASH_HEX_LENGTH) == 0) {
            printf(" OK\n");
        }
        else {
            printf(" FALLITO!\n");
            printf("    Atteso : %s\n", expected_hash);
            printf("    Trovato: %s\n", current_hash);
            errors++;
        }
    }

    free(json_content);

    printf("\n=== VERIFICA COMPLETATA ===\n");
    if (errors == 0) {
        printf("Tutti i file sono integri.\n");
    }
    else {
        printf("%d file corrotti o mancanti!\n", errors);
        printf("Premi INVIO per uscire...");
        getchar();
    }
    return errors ? 1 : 0;
}


int main(int argc, char* argv[])
{
    if (argc != 3) {
        printf("Uso: sha256folder.exe <cartella> generate|verify\n");
        return 1;
    }

    char* folder = argv[1];
    const char* mode = argv[2];

    // Costruisci percorso teorico
    char* folder_name = strrchr(folder, '\\');
    folder_name = folder_name ? folder_name + 1 : (char*)folder;

    char json_path[MAX_PATH];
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



