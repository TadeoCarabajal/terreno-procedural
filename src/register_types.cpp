#include "planet_generator.h"
#include "planet_terrain.h"

#include <gdextension_interface.h>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/core/defs.hpp>
#include <godot_cpp/godot.hpp>

using namespace godot;

namespace {

void initialize_terreno(ModuleInitializationLevel level) {
	if (level != MODULE_INITIALIZATION_LEVEL_SCENE) {
		return;
	}
	GDREGISTER_CLASS(PlanetGenerator);
	GDREGISTER_CLASS(PlanetTerrain);
}

void uninitialize_terreno(ModuleInitializationLevel level) {
	(void)level;
}

} // namespace

extern "C" {

GDExtensionBool GDE_EXPORT terreno_library_init(GDExtensionInterfaceGetProcAddress get_proc_address,
		GDExtensionClassLibraryPtr library, GDExtensionInitialization *r_initialization) {
	GDExtensionBinding::InitObject init_obj(get_proc_address, library, r_initialization);
	init_obj.register_initializer(initialize_terreno);
	init_obj.register_terminator(uninitialize_terreno);
	init_obj.set_minimum_library_initialization_level(MODULE_INITIALIZATION_LEVEL_SCENE);
	return init_obj.init();
}

}
