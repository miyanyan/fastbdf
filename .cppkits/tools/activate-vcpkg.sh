if [ -z "${VCPKG_ROOT:-}" ] && [ -f "$PIXI_PROJECT_ROOT/vcpkg.json" ]; then
    export VCPKG_ROOT="$PIXI_PROJECT_ROOT/.tools/vcpkg"
fi
