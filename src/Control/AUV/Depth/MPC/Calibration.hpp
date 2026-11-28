//***************************************************************************
// Copyright 2007-2026 Universidade do Porto - Faculdade de Engenharia      *
// Laboratório de Sistemas e Tecnologia Subaquática (LSTS)                  *
//***************************************************************************
// This file is part of DUNE: Unified Navigation Environment.               *
//                                                                          *
// Commercial Licence Usage                                                 *
// Licencees holding valid commercial DUNE licences may use this file in    *
// accordance with the commercial licence agreement provided with the       *
// Software or, alternatively, in accordance with the terms contained in a  *
// written agreement between you and Faculdade de Engenharia da             *
// Universidade do Porto. For licensing terms, conditions, and further      *
// information contact lsts@fe.up.pt.                                       *
//                                                                          *
// Modified European Union Public Licence - EUPL v.1.1 Usage                *
// Alternatively, this file may be used under the terms of the Modified     *
// EUPL, Version 1.1 only (the "Licence"), appearing in the file LICENCE.md *
// included in the packaging of this file. You may not use this work        *
// except in compliance with the Licence. Unless required by applicable     *
// law or agreed to in writing, software distributed under the Licence is   *
// distributed on an "AS IS" basis, WITHOUT WARRANTIES OR CONDITIONS OF     *
// ANY KIND, either express or implied. See the Licence for the specific    *
// language governing permissions and limitations at                        *
// https://github.com/LSTS/dune/blob/master/LICENCE.md and                  *
// http://ec.europa.eu/idabc/eupl.html.                                     *
//***************************************************************************
// Author: João Bogas                                                       *
//***************************************************************************

#ifndef CONTROL_AUV_DEPTH_MPC_CALIBRATION_HPP_INCLUDED_
#define CONTROL_AUV_DEPTH_MPC_CALIBRATION_HPP_INCLUDED_

// ISO C++ 98 headers.
#include <cmath>
#include <string>

// DUNE headers.
#include <DUNE/DUNE.hpp>

// Local headers.
#include "Identification.hpp"

namespace Control
{
  namespace AUV
  {
    namespace Depth
    {
      namespace MPC
      {
        //! Calibration of the pitch loop from a test record, in its own
        //! thread: fit of the pitch model and of the second-order step
        //! response. The inputs are copied at construction and the result
        //! is read once the thread is dead.
        class Calibration: public DUNE::Concurrency::Thread
        {
        public:
          //! Inputs.
          struct Input
          {
            //! Test record.
            PitchRecord rec;
            //! Pitch controller of the autopilot.
            PitchLoop pitch_loop;
            //! Control period (s).
            double timestep;
            //! Length of the windows of the model fit (s).
            double window;
            //! Largest delay of the model fit (s).
            double max_delay;
            //! Largest delay of the step response fit (s).
            double max_step_delay;
          };

          //! Result.
          struct Output
          {
            //! Fits.
            Identification::ModelFit fit;
            Identification::StepFit step;
            //! Mean forward speed of the test (m/s).
            double speed;
            //! Response time of the fitted pitch loop (s).
            double t63;
            //! True if the fits ran.
            bool valid;
            //! Why the result is not valid.
            std::string reason;
            //! Computation time (s).
            double seconds;
          };

          Calibration(const Input& in):
            m_in(in)
          {
            m_out.valid = false;
            m_out.speed = 0.0;
            m_out.t63 = 0.0;
            m_out.seconds = 0.0;
          }

          //! Result, once the thread is dead.
          const Output&
          getOutput(void) const
          {
            return m_out;
          }

        protected:
          void
          run(void)
          {
            const double start = DUNE::Time::Clock::get();
            compute();
            m_out.seconds = DUNE::Time::Clock::get() - start;
          }

        private:
          //! Inputs.
          Input m_in;
          //! Result.
          Output m_out;

          void
          compute(void)
          {
            const PitchRecord& rec = m_in.rec;
            const double dt = m_in.timestep;
            const unsigned n = static_cast<unsigned>(rec.pref.size());
            const unsigned length = static_cast<unsigned>(Solver::roundEven(m_in.window / dt));
            const unsigned windows = (length > 0) ? n / length : 0;

            if (windows < 2)
            {
              m_out.reason = DTR("record too short");
              return;
            }

            double speed = 0.0;
            for (unsigned i = 0; i < n; ++i)
              speed += rec.u[i];
            m_out.speed = speed / n;

            const unsigned step_delay = static_cast<unsigned>(Solver::roundEven(m_in.max_step_delay / dt));
            m_out.step = Identification::fitStep(rec, 0, n, dt, step_delay);

            const unsigned delay = static_cast<unsigned>(Solver::roundEven(m_in.max_delay / dt));
            m_out.fit = Identification::fitModel(rec, 0, windows, length, m_in.pitch_loop, dt, delay);
            if (!m_out.fit.valid)
            {
              m_out.reason = DTR("model fit failed");
              return;
            }

            m_out.t63 = Identification::loopT63(m_out.fit.model, m_in.pitch_loop, m_out.speed);
            if (!std::isfinite(m_out.t63) || !(m_out.t63 > 0.0))
            {
              m_out.reason = DTR("fitted pitch loop has no step response");
              return;
            }

            m_out.valid = true;
          }
        };
      }
    }
  }
}

#endif
