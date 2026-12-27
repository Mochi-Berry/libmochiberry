# bash completion for takegawa (TGPM)
# Install: source this file from ~/.bashrc, or drop it in
# /etc/bash_completion.d/takegawa (or $(brew --prefix)/etc/bash_completion.d).

_takegawa() {
  local cur prev words cword
  _init_completion 2>/dev/null || {
    cur="${COMP_WORDS[COMP_CWORD]}"
    prev="${COMP_WORDS[COMP_CWORD-1]}"
  }

  local commands="add ci doctor exec gc help info init install list
                  outdated pack publish remove resolve run store update
                  verify why version"

  local flags="--frozen-lockfile --global --help --mochi --all --dry-run
               --copy --linked --prod --registry --link-mode --verbose
               --version --yes --json --tag"

  if [ "$COMP_CWORD" -eq 1 ]; then
    COMPREPLY=( $(compgen -W "$commands --version --help" -- "$cur") )
    return 0
  fi

  case "$prev" in
    --registry) COMPREPLY=( $(compgen -W "github local file:" -- "$cur") ); return 0 ;;
    --link-mode) COMPREPLY=( $(compgen -W "junction symlink copy" -- "$cur") ); return 0 ;;
    --tag)       COMPREPLY=( $(compgen -W "latest next" -- "$cur") ); return 0 ;;
  esac

  if [[ "$cur" == -* ]]; then
    COMPREPLY=( $(compgen -W "$flags" -- "$cur") )
    return 0
  fi

  case "${COMP_WORDS[1]}" in
    remove|update|why|info|exec|run)
      # complete with installed package names
      local pkgs=""
      local d
      for d in ./node_modules/*/ ./mochi_modules/*/; do
        [ -d "$d" ] && pkgs="$pkgs $(basename "$d")"
      done
      COMPREPLY=( $(compgen -W "$pkgs" -- "$cur") )
      ;;
    *)
      # complete with local directories and tarballs
      COMPREPLY=( $(compgen -d -- "$cur") $(compgen -f -X '!*.tgz' -- "$cur") )
      ;;
  esac
}

complete -F _takegawa takegawa 2>/dev/null
