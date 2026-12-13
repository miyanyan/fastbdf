"""Google Benchmark filters shared by the comparison drivers."""


def native_engines(context):
    return ["fastbdf C++", "EDFlib"] + (["BioSig"] if "BioSig" in context else [])


def engine_pattern(name):
    return name.replace("+", "[+]")
