# fimenu

Fork do [dmenu](https://tools.suckless.org/dmenu/) com suporte a múltiplas fontes (emoji/nerd fonts) e layout horizontal.

## Dependências

- X11 (libx11)
- Xinerama (libxinerama)
- Xft + FontConfig (libxft, fontconfig)
- Nerd Fonts (TerminessNerdFont)
- Noto Color Emoji

## Compilar

```bash
make
```

## Instalar

```bash
sudo make install
```

## Uso básico

```bash
echo -e "opção1\nopção2\nopção3" | fimenu -p "escolha: "
```

## Opções

| Flag | Descrição |
|------|-----------|
| `-i` | Busca case-insensitive |
| `-l N` | Mostra N linhas (layout vertical) |
| `-p TEXT` | Define o prompt |
| `-fn FONT` | Define a fonte |
| `-m N` | Monitor específico |
| `-nb COLOR` | Cor de fundo normal |
| `-nf COLOR` | Cor do texto normal |
| `-sb COLOR` | Cor de fundo selecionado |
| `-sf COLOR` | Cor do texto selecionado |
| `-b` | Menu na parte inferior |
| `-f` | Modo rápido (lê stdin antes de grab keyboard) |
| `-w WINDOWID` | Embute em uma janela |

## Atalhos

| Tecla | Ação |
|-------|------|
| Ctrl+J / Enter | Seleciona item |
| Ctrl+Shift+Y | Cola da selection primária |
| Ctrl+K | Limpa input até o cursor |
| Ctrl+U | Limpa input antes do cursor |
| Ctrl+W | Deleta palavra anterior |
| Ctrl+A / Home | Início do input |
| Ctrl+E / End | Fim do input |
| Ctrl+J / Ctrl+N | Próximo item |
| Ctrl+P | Item anterior |
| Ctrl+[ | Sai sem selecionar |

## Exemplo: script de sessão

```bash
#!/usr/bin/env bash

choice=$(echo -e "Run\nShutdown\nReboot\nLogout" | \
    fimenu -i -p "  ")

case "$choice" in
    "Run")
        cmd=$(compgen -c | sort -u | fimenu -i -l 10 -p "Run")
        [ -n "$cmd" ] && exec "$cmd"
        ;;
    "Shutdown") shutdown now ;;
    "Reboot") reboot ;;
    "Logout") pkill -KILL -u "$USER" ;;
esac
```
