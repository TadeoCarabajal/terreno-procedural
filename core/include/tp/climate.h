#pragma once

// Clima medio anual y biomas sobre la grilla macro.
//
// Se calcula después del relieve (DrainageSimulator) y en este orden:
//
//  1. Temperatura media anual: latitud, altitud (gradiente de -6,5 °C/km)
//     y continentalidad (distancia al mar).
//  2. Vientos predominantes por bandas de latitud, como en la Tierra:
//     alisios (0-30°), oestes (30-60°) y polares del este (60-90°), con una
//     perturbación suave de ruido para que las bandas no sean perfectas.
//  3. Transporte de humedad: el océano evapora según su temperatura, el
//     viento lleva el vapor celda a celda y llueve por:
//       - ascenso de gran escala según la latitud (ZCIT en el ecuador,
//         frente polar cerca de 60°; subsidencia y desiertos cerca de 30°),
//       - ascenso orográfico cuando el viento sube una ladera,
//       - saturación: el aire que se enfría al subir no puede retener el
//         vapor (Clausius-Clapeyron). Al bajar del otro lado se calienta y
//         queda seco: sombra de lluvia.
//     El resultado se escala para que la media del planeta sea la pedida.
//  4. Evapotranspiración real con la curva de Budyko (ecuación de Fu) a
//     partir de la evapotranspiración potencial, que depende de la
//     temperatura. Escorrentía = precipitación - evapotranspiración; en los
//     lagos se descuenta la evaporación de la superficie libre.
//  5. Bioma según el diagrama de Whittaker (temperatura x precipitación).
//
// Las unidades son °C, metros por año y metros.

#include "tp/drainage.h"
#include "tp/vec3.h"

#include <cstdint>
#include <vector>

namespace tp {

enum class Biome : uint8_t {
	OCEAN = 0,
	SEA_ICE,
	LAKE,
	ICE_SHEET, // casquetes y glaciares
	TUNDRA,
	BOREAL_FOREST, // taiga
	COLD_DESERT, // desierto templado o frío
	TEMPERATE_GRASSLAND, // estepa, pradera, pampa
	SHRUBLAND, // matorral y bosque abierto (mediterráneo)
	TEMPERATE_FOREST, // bosque templado caducifolio o mixto
	TEMPERATE_RAINFOREST, // bosque templado lluvioso
	HOT_DESERT,
	SAVANNA,
	TROPICAL_SEASONAL_FOREST,
	TROPICAL_RAINFOREST,
	COUNT
};

const char *biome_name(Biome b); // nombre en español

struct ClimateParams {
	uint64_t seed = 1;

	// Temperatura del aire a nivel del mar (media anual).
	double equator_temperature_c = 27.0;
	double pole_temperature_c = -25.0;
	double lapse_rate_c_per_km = 6.5;
	// Continentalidad: interiores más cálidos en el trópico y más fríos en
	// latitudes altas que la costa a la misma latitud.
	double continentality_distance_km = 1000.0;
	double continental_warming_c = 2.0; // en el ecuador
	double continental_cooling_c = 9.0; // en los polos

	// Vientos
	double wind_noise_degrees = 20.0; // desvío máximo de la dirección por ruido

	// Humedad y lluvia
	double mean_precipitation_m_per_yr = 1.0; // media del planeta (Tierra: ~1 m)
	double ocean_relative_humidity = 0.85; // a la que tiende el aire sobre el mar
	double rain_length_km = 2000.0; // recorrido típico del vapor con ascenso fuerte
	double orographic_height_m = 1500.0; // ascenso que descarga ~63% del vapor
	double terrain_smoothing_km = 150.0; // escala del relieve que ve el viento
	double land_recycling = 0.35; // fracción de la lluvia en tierra que vuelve al aire
	double transport_distance_km = 20000.0; // cuánto se simula el transporte

	// Evapotranspiración
	double budyko_omega = 2.6; // parámetro de la ecuación de Fu
};

class ClimateSimulator {
public:
	ClimateSimulator(const DrainageSimulator &terrain, const ClimateParams &params);

	// Calcula temperatura, vientos, precipitación, escorrentía y biomas.
	void generate();

	// Pasa la escorrentía al drenaje y recalcula los caudales.
	void apply_to_drainage(DrainageSimulator &terrain) const;

	const ClimateParams &params() const { return params_; }

	double temperature(uint32_t c) const { return temperature_[c]; } // °C, en la superficie
	double precipitation(uint32_t c) const { return precipitation_[c]; } // m/año
	double evapotranspiration(uint32_t c) const { return evapotranspiration_[c]; } // m/año
	double runoff(uint32_t c) const { return runoff_[c]; } // m/año (negativo en lagos áridos)
	const Vec3 &wind(uint32_t c) const { return wind_[c]; } // tangente, módulo relativo [0, 1]
	double continentality(uint32_t c) const { return continentality_[c]; } // 0 costa, 1 interior
	Biome biome(uint32_t c) const { return static_cast<Biome>(biome_[c]); }

	const std::vector<double> &runoffs() const { return runoff_; }
	const std::vector<double> &precipitations() const { return precipitation_; }
	const std::vector<double> &temperatures() const { return temperature_; }

	// Temperatura del aire para una latitud (radianes) y altura sobre el mar,
	// sin continentalidad. Útil para pruebas y para el detalle local.
	double base_temperature(double latitude_rad, double altitude_m) const;
	// Bioma para una temperatura media anual (°C) y una precipitación (m/año).
	static Biome classify(double temperature_c, double precipitation_m_per_yr);
	// Evapotranspiración potencial (m/año) para una temperatura media anual.
	static double potential_evapotranspiration(double temperature_c);

private:
	void compute_continentality();
	void compute_temperature();
	void compute_wind();
	void compute_precipitation();
	void compute_water_balance();
	void compute_biomes();

	const DrainageSimulator &terrain_;
	const CubeSphere &grid_;
	ClimateParams params_;

	std::vector<double> continentality_;
	std::vector<double> temperature_;
	std::vector<Vec3> wind_;
	std::vector<double> precipitation_;
	std::vector<double> evapotranspiration_;
	std::vector<double> runoff_;
	std::vector<uint8_t> biome_;
};

} // namespace tp
