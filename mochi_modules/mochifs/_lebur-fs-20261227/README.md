# Lebur fs -> mochifs (2026-12-27)

Aturan Sensei: dedup hanya kode ganda DAN sama persis; yang beda tetap diangkut, jangan dibuang.

- Identik (dedup, tidak disalin ulang): 2 file — daftar di MANIFEST-LEBUR.json
- Beda (versi fs disimpan verbatim, kanonik mochifs tetap yang aktif): 14 file di `files/<path-asli>`
- Hanya ada di fs (diangkut ke path natural di mochifs): 1 file
- Hanya ada di mochifs (tetap): 20 file

Folder asal fs tidak dihapus: dipindah ke ~/quarantine-uploads-sisa4-berry8-20261227/fs (lihat ROLLBACK.txt di sana).
File beda tidak ditimpa ke path aktif karena itu akan memundurkan/mengganti identitas kanonik; versi bedanya utuh di sini untuk dipilih manual.
