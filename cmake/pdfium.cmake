# PDFium (the PDF engine from Chromium; BSD-3/Apache-2.0) for the manual viewer.
# Official prebuilt Windows binaries from bblanchon/pdfium-binaries, pinned by version and
# checksum. The app loads pdfium.dll at run time, so it's copied next to the exe.
set(SMBG_PDFIUM_VERSION 8179)
set(SMBG_PDFIUM_DIR ${CMAKE_BINARY_DIR}/_deps/pdfium)
set(SMBG_PDFIUM_TGZ ${SMBG_PDFIUM_DIR}/pdfium-win-x64.tgz)
if(NOT EXISTS ${SMBG_PDFIUM_DIR}/bin/pdfium.dll)
  file(DOWNLOAD
    https://github.com/bblanchon/pdfium-binaries/releases/download/chromium%2F${SMBG_PDFIUM_VERSION}/pdfium-win-x64.tgz
    ${SMBG_PDFIUM_TGZ}
    EXPECTED_HASH SHA256=836a77c9053f624839c66010cddea7b675628a36b8831d2330178bb169d241b6
    SHOW_PROGRESS)
  file(ARCHIVE_EXTRACT INPUT ${SMBG_PDFIUM_TGZ} DESTINATION ${SMBG_PDFIUM_DIR})
endif()
set(SMBG_PDFIUM_DLL ${SMBG_PDFIUM_DIR}/bin/pdfium.dll)
