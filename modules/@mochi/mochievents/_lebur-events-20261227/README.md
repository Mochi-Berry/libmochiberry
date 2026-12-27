# Lebur events -> mochievents (2026-12-27)

Aturan Sensei: dedup hanya kode ganda DAN sama persis; yang beda tetap diangkut, jangan dibuang.

- Identik (dedup, tidak disalin ulang): 3 file — daftar di MANIFEST-LEBUR.json
- Beda (versi events disimpan verbatim, kanonik mochievents tetap yang aktif): 13 file di `files/<path-asli>`
- Hanya ada di events (diangkut ke path natural di mochievents): 1 file
- Hanya ada di mochievents (tetap): 7 file

Folder asal events tidak dihapus: dipindah ke ~/quarantine-uploads-sisa4-berry8-20261227/events (lihat ROLLBACK.txt di sana).
File beda tidak ditimpa ke path aktif karena itu akan memundurkan/mengganti identitas kanonik; versi bedanya utuh di sini untuk dipilih manual.
