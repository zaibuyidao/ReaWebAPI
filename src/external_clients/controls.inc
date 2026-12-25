  GROUPBOX "External Clients", 1009, 10, 44, 310, 120
  CONTROL "Enable External Client Server", 1010, "Button", BS_AUTOCHECKBOX | WS_TABSTOP, 20, 54, 167, 12
  CONTROL "Enable HTTP API", 1017, "Button", BS_AUTOCHECKBOX | WS_TABSTOP, 198, 54, 110, 12
  LTEXT "Port:", -1, 20, 74, 20, 12
  EDITTEXT 1011, 40, 71, 30, 14, ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP
  CONTROL "Allow LAN access (trusted networks only, unencrypted)", 1015, "Button", BS_AUTOCHECKBOX | WS_TABSTOP, 78, 72, 235, 12
  LTEXT "The token grants full API access, including files and actions.", -1, 20, 90, 290, 12
  LTEXT "Token:", -1, 20, 108, 30, 12
  EDITTEXT 1012, 51, 105, 254, 14, ES_PASSWORD | ES_READONLY | ES_AUTOHSCROLL
  PUSHBUTTON "Copy", 1013, 20, 125, 50, 14
  PUSHBUTTON "Regenerate", 1014, 76, 125, 68, 14
  LTEXT "Regenerating the token will disconnect all external clients.", -1, 20, 146, 285, 12
